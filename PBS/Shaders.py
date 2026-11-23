#!/usr/bin/env python3

"""Slang -> SPIR-V -> C++ header, driven by PBS.

Why this exists
---------------
Slang is the shader language for Prime. The SDL3 GPU path consumes SPIR-V, so
the pipeline is:

    foo.slang  --slangc-->  .spv  --embed as bytes-->  Generated/Shaders/foo.h

The engine includes that header and gets `static const unsigned char` arrays,
which go straight to SDL_CreateGPUShader. No slangc dependency at runtime, no
files to ship, no parsing at load time.

What changed from the GLSL version
----------------------------------
This used to emit GLSL text for a GL 3.3 context, and the generated header held
`static const char*` string literals. SPIR-V is binary, so the header now holds
byte arrays plus their lengths. Everything else - the stage loop, the header
guard, the abort-on-failure behaviour - is unchanged.

Constraints discovered while building this, worth keeping in mind:
  * Every entry point must be compiled as its own invocation (-entry/-stage).
  * Slang's SPIR-V backend only emits SPIR-V 1.3 or later. Asking for 1.0
    warns and silently produces 1.3+ anyway; validate with
    `spirv-val --target-env vulkan1.2`.
  * slangc loads `spirv-opt` and `slang-glslang` from ITS OWN bin/lib pair.
    Without that bin on PATH and that lib on LD_LIBRARY_PATH it fails with
    "failed to load downstream compiler 'spirv-opt'" even though the binary
    sits right beside it and runs fine standalone. The subprocess environment
    is therefore extended explicitly below - this is the single most confusing
    failure in this file.

Where slangc lives
------------------
It is not on PATH here. PBS looks in a few known places and also honours the
SLANGC environment variable, so the location can be overridden without editing
this file.
"""

from datetime import datetime
from pathlib import Path
import os
import shutil
import subprocess


# Directories searched for slangc, in order. The VulkanSDK path is where it
# lives on this machine; the others are the usual install locations.
SLANGC_SEARCH = [
    os.environ.get("SLANGC", ""),
    "/usr/local/bin/slangc",
    "/usr/bin/slangc",
    "/opt/slang/bin/slangc",
]

SLANGC_GLOBS = [
    # VulkanSDK drops slangc under its bin dir; version numbers vary, so glob.
    "/mnt/*/home/*/VulkanSDK/*/*/x86_64/bin/slangc",
    "/mnt/*/VulkanSDK/*/*/x86_64/bin/slangc",
    str(Path.home() / "VulkanSDK/*/*/x86_64/bin/slangc"),
]

# Which shader stages to compile, and how to name the resulting C++ symbols.
STAGES = [
    ("vertex",   "vs"),
    ("fragment", "fs"),
]

# The SPIR-V version slangc emits.
#
# WHY THIS IS PINNED AND NOT LEFT AT THE DEFAULT: slangc defaults to SPIR-V 1.5,
# and Dawn (via spirv-tools) validates against SPV_ENV_VULKAN_1_1, which accepts
# at most SPIR-V 1.3. A 1.5 module is rejected with the unhelpful message
# "Produced invalid SPIRV. Please file a bug at https://crbug.com/tint." - and
# the pipeline silently never draws.
#
# Verified on this machine with spirv-val:
#   SPIR-V 1.5 -> "Invalid SPIR-V binary version 1.5 for target environment SPIR-V 1.3"
#   SPIR-V 1.4 -> same rejection (this spirv-tools build tops out at 1.3)
#   SPIR-V 1.3 -> passes cleanly, both stages
#
# SDL_GPU accepts 1.3 as well, so one version serves both backends. The spelling
# is LOWERCASE: `-profile SPIRV_1_3` is rejected as "unknown profile", which is
# a trap worth recording.
SPIRV_PROFILE = "spirv_1_3"

# The Vulkan target environment the SPIR-V is validated against. Vulkan 1.2 is
# the floor here because Slang will not emit below SPIR-V 1.3.
SPIRV_TARGET_ENV = "vulkan1.2"


def find_slangc():
    """Return the path to slangc, or None if it cannot be found."""
    for candidate in SLANGC_SEARCH:
        if candidate and Path(candidate).is_file() and os.access(candidate, os.X_OK):
            return Path(candidate)

    # Glob search, newest-looking match wins. Sorted so the result is stable.
    for pattern in SLANGC_GLOBS:
        matches = sorted(Path("/").glob(pattern.lstrip("/")))
        for match in reversed(matches):
            if match.is_file() and os.access(match, os.X_OK):
                return match
    return None


def slangc_env(slangc: Path) -> dict:
    """The environment slangc needs to find its sibling tools and libraries.

    Why this is necessary: slangc shells out to `spirv-opt` and loads
    `slang-glslang.so`. Both live next to it, but it looks them up via PATH and
    LD_LIBRARY_PATH rather than relative to its own binary. Without these two
    entries every SPIR-V compile fails with

        error 100: failed to load downstream compiler 'spirv-opt'

    which reads like a broken install rather than a lookup problem.
    """
    env = os.environ.copy()
    bin_dir = slangc.parent
    lib_dir = bin_dir.parent / "lib"

    env["PATH"] = f"{bin_dir}:{env.get('PATH', '')}"
    if lib_dir.is_dir():
        env["LD_LIBRARY_PATH"] = f"{lib_dir}:{env.get('LD_LIBRARY_PATH', '')}"
    return env


def sanitise(name: str) -> str:
    """Turn a shader file stem into a valid C++ identifier fragment."""
    return "".join(c if c.isalnum() else "_" for c in name)


def emit(text_fn, line: str):
    """Send one line to the PBS terminal and log. Injected so this module does
    not need to import PBS.py (which would create a circular import)."""
    text_fn(line)


def compile_one(slangc: Path, source: Path, stage: str, entry: str, out_path: Path,
                run_logged, emit):
    """Run slangc for one stage. Returns True on success."""
    command = [
        str(slangc),
        str(source),
        "-target", "spirv",
        # Pin the SPIR-V version. See SPIRV_PROFILE above for why 1.3 and not
        # the default 1.5, and why the spelling is lowercase.
        "-profile", SPIRV_PROFILE,
        "-entry", entry,
        "-stage", stage,
        "-o", str(out_path),
    ]
    emit(f"Compiling Shader Stage '{stage}' Entry '{entry}' From {source.name}")

    # run_logged does not take an env, so the environment is set around it.
    # This is the only place in PBS that needs a modified environment.
    saved = {k: os.environ.get(k) for k in ("PATH", "LD_LIBRARY_PATH")}
    os.environ.update(slangc_env(slangc))
    try:
        code = run_logged(command, f"shader-{stage}")
    finally:
        for k, v in saved.items():
            if v is None:
                os.environ.pop(k, None)
            else:
                os.environ[k] = v

    if code != 0:
        emit(f"Shader Stage '{stage}' FAILED (slangc exited {code})")
        return False

    if not out_path.is_file() or out_path.stat().st_size == 0:
        emit(f"Shader Stage '{stage}' FAILED (no SPIR-V written)")
        return False
    return True


def write_byte_array(f, symbol: str, data: bytes):
    """Emit one `static const unsigned char` array, 16 bytes per line."""
    f.write(f"static const unsigned char {symbol}[] = {{\n")
    for i in range(0, len(data), 16):
        chunk = data[i:i + 16]
        f.write("    " + ", ".join(f"0x{b:02X}" for b in chunk) + ",\n")
    f.write("};\n")
    f.write(f"static const size_t {symbol}_size = sizeof({symbol});\n\n")


def build_shader(slangc: Path, source: Path, generated_dir: Path, run_logged, emit):
    """Compile one .slang file and write its C++ header.

    Returns the path to the generated header, or None on failure.
    """
    stem = sanitise(source.stem)

    # Intermediate SPIR-V lives in the generated dir so it can be inspected
    # with spirv-dis when something goes wrong - deleting it makes debugging
    # blind.
    generated_dir.mkdir(parents=True, exist_ok=True)

    pieces = {}          # stage -> spv bytes
    for stage, prefix in STAGES:
        spv_path = generated_dir / f"{stem}.{prefix}.spv"
        if not compile_one(slangc, source, stage, f"{prefix}Main", spv_path,
                           run_logged, emit):
            return None
        pieces[stage] = spv_path.read_bytes()

    # Header guard and symbol names are derived from the file stem, so adding a
    # new shader never requires touching this file.
    header = generated_dir / f"{stem}.h"

    with header.open("w", encoding="utf-8") as f:
        f.write("// GENERATED BY PBS - DO NOT EDIT.\n")
        f.write(f"// Source: {source.name}\n")
        f.write(f"// Generated: {datetime.now().isoformat(timespec='seconds')}\n")
        f.write("//\n")
        f.write("// SPIR-V emitted by slangc, embedded as byte arrays so the\n")
        f.write("// engine needs no shader compiler at runtime.\n")
        f.write("\n")
        f.write("#pragma once\n")
        f.write("#include <cstddef>\n")
        f.write("\n")
        for stage, prefix in STAGES:
            symbol = f"{stem}_{prefix}_spv"
            f.write(f"// --- {stage} stage ---\n")
            write_byte_array(f, symbol, pieces[stage])

    emit(f"Wrote Generated Shader Header {header}")
    return header


def build_all_shaders(project_dir: Path, run_logged, emit) -> bool:
    """Compile every .slang under Engine/Rendering/Shaders.

    Returns False if slangc is missing or any shader failed - the caller should
    stop the build in that case, because the engine will not link without the
    generated headers.
    """
    slangc = find_slangc()
    if slangc is None:
        emit("ERROR: slangc Not Found. Set the SLANGC Environment Variable.")
        emit("Searched: " + ", ".join(SLANGC_SEARCH) + ", plus VulkanSDK globs")
        return False

    emit(f"Using slangc At {slangc}")

    shader_dir = project_dir / "Engine" / "Rendering" / "Shaders"
    if not shader_dir.is_dir():
        emit(f"No Shader Directory At {shader_dir}, Skipping")
        return True

    sources = sorted(shader_dir.glob("*.slang"))
    if not sources:
        emit(f"No .slang Files In {shader_dir}, Skipping")
        return True

    generated_dir = project_dir / "Generated" / "Shaders"
    ok = True
    for source in sources:
        if build_shader(slangc, source, generated_dir, run_logged, emit) is None:
            ok = False
    return ok
