#!/usr/bin/env python3

from datetime import datetime

from pathlib import *

import argparse

import os

import pty

import re

import subprocess

import platform

required_libraries = ["SDL3"]

# ---- Dawn / WebGPU ----
#
# The engine links BOTH GPU backends so PRIME_GPU_BACKEND=dawn|sdl can switch at
# runtime. That makes Dawn a hard BUILD dependency: without these paths,
# GPU_Dawn.cpp cannot find webgpu/webgpu_cpp.h and the link fails on webgpu
# symbols.
#
# THE LINK LINE IS THE FRAGILE PART. Dawn is a static library that pulls in
# abseil, and every libabsl_*.a must be inside --start-group/--end-group because
# abseil's pieces reference each other CIRCULARLY. A single pass leaves
# unresolved absl::lts_* symbols. This exact mistake cost time in Tests/DawnProof.
DAWN_ROOT = Path(os.environ.get("VCPKG_ROOT", str(Path.home() / "vcpkg"))) \
            / "installed" / "x64-linux"
DAWN_AVAILABLE = (DAWN_ROOT / "include" / "webgpu" / "webgpu_cpp.h").is_file()

arguments = argparse.ArgumentParser(description="Prime's Build System")

arguments.add_argument("--WithExecute", action="store_true")

# --Release builds with optimisation. The default stays unoptimised ON PURPOSE:
# -O0 keeps every variable visible in a debugger and every line mapping exact,
# which matters for an engine you are reading line by line. -O2 moves and
# eliminates code, so a breakpoint can jump and a variable can report
# "<optimized out>".
#
# Measured on the binding hot path (2000 bindings, 1000 frames):
#     -O0 uncached 0.290 us/binding/frame   -O2 uncached 0.043 us   (6.7x)
#     -O0 cached   0.152 us/binding/frame   -O2 cached   0.011 us   (13.8x)
# So -O2 is a bigger win than any algorithmic change made so far.
arguments.add_argument("--Release", action="store_true")
args = arguments.parse_args()
# Where the project lives. Set once here so the log can be opened before the
# very first message is printed (otherwise "Collecting Files" would be missed).
project_dir: Path = Path(__file__).resolve().parent.parent

included_directories = []

library_directories = []

included_files = []

ANSI_CYAN = '\033[36m'
ANSI_RESET = '\033[0m'

# ANSI escape sequences (the colour codes above, plus anything a compiler or
# the engine emits). They are stripped before writing to the log so the file
# stays readable plain text, while the terminal keeps its colours.
ANSI_PATTERN = re.compile(r'\x1b\[[0-9;]*[A-Za-z]')

log_file = None

log_path: Path = None

def get_timestamp():
    now = datetime.now()
    return now.strftime("%I:%M:%S.%f")[:-3] + now.strftime(" %p")

def open_log():
    """Create logs/ if needed and open one log file for this run."""
    global log_file, log_path
    logs_dir = project_dir / "logs"
    logs_dir.mkdir(parents=True, exist_ok=True)
    # Sortable, filesystem-safe: 2026-11-15_16-58-31.log
    log_path = logs_dir / (datetime.now().strftime("%Y-%m-%d_%H-%M-%S") + ".log")
    log_file = log_path.open("w", encoding="utf-8")

def emit(text: str):
    """Print one line to the terminal AND copy it to the log file."""
    # flush=True matters: if stdout is a file or a pipe (redirected, or piped
    # into `tee`), Python block-buffers it, so nothing would appear until the
    # process exits. One flush per line keeps it live in every case.
    print(text, flush=True)
    if log_file:
        log_file.write(ANSI_PATTERN.sub("", text) + "\n")
        # Flush every line so the log is live: you can `tail -f` it while the
        # engine runs, and a crash cannot swallow the last messages.
        log_file.flush()

def output(log: str):
    emit(f"[{get_timestamp()}]{ANSI_CYAN} [Prime Build System] [INFO] [{log}]{ANSI_RESET}")

def run_logged(command, label: str) -> int:
    """Run a command, streaming its output live to the terminal and the log.

    Why a pty instead of a pipe: a program writing to a pipe gets a 4 KB
    buffer, so nothing appears until it exits. A program writing to a
    terminal gets line buffering, so every printf shows up immediately -
    which is what you want for engine logs. The child cannot tell the
    difference between this pty and a real terminal.
    """
    # Accept either a list of args or a bare path (a Path is not iterable,
    # so it has to be wrapped before the join below).
    if isinstance(command, (str, Path)):
        argv = [str(command)]
    else:
        argv = [str(part) for part in command]

    master_fd, slave_fd = pty.openpty()
    proc = subprocess.Popen(
        argv,
        stdin=subprocess.DEVNULL,
        stdout=slave_fd,
        stderr=slave_fd,
    )
    os.close(slave_fd)  # the child holds its own copy; we only keep the master

    pending = ""
    while True:
        try:
            chunk = os.read(master_fd, 4096)
        except OSError:
            break  # the child closed its end of the terminal
        if not chunk:
            break
        pending += chunk.decode("utf-8", errors="replace")
        # A read can end mid-line, so only emit complete lines and carry the
        # remainder over to the next read.
        while "\n" in pending:
            line, pending = pending.split("\n", 1)
            emit(line.rstrip("\r"))
    if pending:
        emit(pending.rstrip("\r"))

    os.close(master_fd)
    return proc.wait()

open_log()

output("Collecting Files")

def string_to_rel(file: str) -> str:
    path_string = Path(file).resolve()
    return str(path_string.relative_to(project_dir))

def scan_project_dir():
    output(f"Project Dir Is {str(project_dir)}")
    for item in project_dir.iterdir():
        if item.suffix == ".pbs":
            output(f"Found PBS File: {(str(item))}")
            output(f"Reading: {string_to_rel(str(item))}")
            reader(item)


def reader(input: Path):
    with input.open() as f:
        for line in f:
            tokenize(line.strip("\n"), input.parent)

def tokenize(input: str, base_dir: Path):
    tokens: list[str] = []
    if input == "":
        return
    each = input.split(" ")
    for i in each:

        if '"' in i:
            tokens.append(f"STR{string_to_rel(i)}")
            continue
        match i:
            case "include":
                tokens.append("inc")
                continue
            case "directory":
                tokens.append("dir")
                continue
            case "file":
                tokens.append("file")
                continue
            case "using":
                tokens.append("use")
                continue
        
    execute(tokens, base_dir)
    
def execute(tokens: list[str], base_dir: Path):
    for i, iop in enumerate(tokens):
        match iop:
            case "inc":
                if tokens[i+1] == "dir":
                    include_dir = tokens[i+2].removeprefix("STR")
                    abs_dir = (base_dir / include_dir[1:-1])
                    output(f"Including Directory {abs_dir}")
                    included_directories.append(str(abs_dir))
                    continue
                elif tokens[i+1] == "file":
                    include_file = tokens[i+2].removeprefix("STR")
                    abs_file = (base_dir / include_file[1:-1]).resolve()
                    output(f"Including File {abs_file}")
                    included_files.append(abs_file)
            case "use":
                next_file: str = tokens[i+1].removeprefix("STR")[1:-1]
                output(f"Using '{next_file}'")
                reader((base_dir / next_file).resolve())


scan_project_dir()

# Shaders first: the engine #includes the generated headers, so they must exist
# before g++ runs. A failure here stops the build rather than letting the
# compiler report a missing header.
import Shaders

output("Compiling Shaders")
if not Shaders.build_all_shaders(project_dir, run_logged, emit):
    output("Error Compiling Shaders")
    output(f"Log Written To {log_path}")
    log_file.close()
    raise SystemExit(1)

output("Building Started")
output(f"Optimisation: {'-O2 (Release)' if args.Release else 'none (Debug)'}")

command = ["g++", "-std=c++26","-freflection"]

# Optimisation only when asked for. See the --Release argument above for why
# the default is deliberately unoptimised.
if args.Release:
    command.append("-O2")

for each in included_files:
    command.append(f"{each}")

for each in required_libraries:
    command.append(f"-l{each}")

for each in included_directories:
    command.append(f"-I{each}")

for each in library_directories:
    command.append(f"-L{each}")

if DAWN_AVAILABLE:
    command.append(f"-I{DAWN_ROOT / 'include'}")
    command.append(f"-L{DAWN_ROOT / 'lib'}")

    # abseil first, inside one group, because its libraries depend on each other
    # circularly. `libabsl_base.a` -> stem is `libabsl_base` -> [3:] is
    # `absl_base`, which is what -l wants.
    absl = sorted(p.stem[3:] for p in (DAWN_ROOT / "lib").glob("libabsl_*.a"))
    command += ["-Wl,--start-group", "-lwebgpu_dawn"]
    command += [f"-l{a}" for a in absl]
    command += ["-lvulkan", "-Wl,--end-group", "-lpthread", "-ldl"]
    output(f"Linking Dawn from {DAWN_ROOT} ({len(absl)} abseil libraries)")
else:
    output(f"WARNING: Dawn not found at {DAWN_ROOT} - GPU_Dawn.cpp cannot build")
output_binary = project_dir / "bin" / "PrimeEngine"
# g++ will not create a missing output directory, so make it here. Without this
# a fresh clone fails at link with "cannot open output file".
output_binary.parent.mkdir(parents=True, exist_ok=True)
output(f"Binary {output_binary}")
command += ["-o", str(output_binary)]

# Both the compiler and the engine stream through run_logged, so warnings,
# errors and every engine printf land in the log in the order they happened.
compile_code = run_logged(command, "compile")

if compile_code == 0:
    if args.WithExecute:
        output("Starting Engine Within (DEBUG) Mode")
        engine_code = run_logged(output_binary, "engine")
        output(f"Engine Exited With Code {engine_code}")
else:
    output("Error Compiling")
    output(f"Compiler Exited With Code {compile_code}")

output(f"Log Written To {log_path}")
log_file.close()