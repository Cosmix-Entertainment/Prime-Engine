#!/usr/bin/env python3

from datetime import datetime

from pathlib import *

import subprocess

import logging

import platform

# Static SDL is not self-contained: it dlopens libwayland-client and libdecor at
# runtime, and its own objects reference -ldl/-lpthread/-lm. These come AFTER
# libSDL3.a on the link line (see BUILD PHASE 2) so the archive can resolve first.
required_libraries = ["udev", "wayland-client", "wayland-egl", "wayland-cursor",
                      "xkbcommon", "decor-0", "GL", "EGL",
                      "X11", "Xext", "Xcursor", "Xi", "Xrandr", "Xfixes",
                      "pthread", "m", "dl"]

project_dir: Path = None

included_directories = []

included_files = []

before: str = ""

now = datetime.now()
formatted = now.strftime("%Y-%m-%d_%H:%M:%S")

file_name = "logs/" + formatted + ".log"

log_path = Path(file_name).resolve()
log_path.touch()

class CompileContainer:
    name: str = ""
    extra: str = ""
    # These MUST be assigned in __init__. The annotations above are only hints -
    # they create no attribute, so .append() on them raises AttributeError
    # ("'CompileContainer' object has no attribute 'inc_dirs'").
    inc_dirs: list
    inc_files: list
    req_libs: list
    flags: list
    def __init__(self, name):
        self.name = name
        self.inc_dirs = []
        self.inc_files = []
        self.req_libs = []
        self.flags = []



CompileContainers: dict[str, CompileContainer] = {}
    

ANSI_CYAN = '\033[36m'
ANSI_RESET = '\033[0m'
def get_timestamp():
    now = datetime.now()
    return now.strftime("%I:%M:%S.%f")[:-3] + now.strftime(" %p")

def output(log: str):
    line = f"[{get_timestamp()}] [Prime Build System] [INFO] [{log}]"
    print(f"{ANSI_CYAN}{line}{ANSI_RESET}")
    with open(file_name, "a") as lf:
        lf.write(line + "\n")

output("Collecting Files")

def string_to_rel(file: str) -> str:
    path_string = Path(file).resolve()
    return str(path_string.relative_to(project_dir))

def scan_project_dir():
    global project_dir
    project_dir = Path(__file__).parent.parent
    project_dir = project_dir.resolve()
    output(f"Project Dir Is {str(project_dir)}")
    for item in project_dir.iterdir():
        if item.suffix == ".pbs":
            output(f"Found PBS File: {(str(item))}")
            output(f"Reading: {string_to_rel(str(item))}")
            reader(item)

def run(command: list[str], log_file, mode: str = "a"):
    with open(log_file, mode) as lf:
        proc = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, bufsize=1)
        for line in proc.stdout:
            print(line, end="")
            lf.write(line)
            lf.flush()
        proc.wait()
        return proc.returncode

    pass

def reader(input: Path):
    with input.open() as f:
        for line in f:
            tokenize(line.strip("\n"), input.parent)

def tokenize(input: str, base_dir: Path):
    global before
    global CompileContainers
    tokens: list[str] = []
    if input == "":
        return
    each = input.split(" ")
    for i in each:
        if before == "":
            if i not in CompileContainers:
                CC: CompileContainer = CompileContainer(i)
                CompileContainers[i] = CC
                output(f"new Compile Container '{i}'")
            tokens.append(i)
            before = i
            
        
        if '"' in i:
            if before == "path":
                tokens.append(f"STR{string_to_rel(i)}")
                before = ""
            elif before == "flag":
                # Flags arrive quoted ("-O2") and several may sit on one line.
                # Collect them into FLG tokens; execute() reads them in one go.
                tokens.append(f"FLG{i}")
            continue
        match i:
            case "include":
                tokens.append("inc")
                before = "path"
                continue
            case "directory":
                tokens.append("dir")
                before = "path"
                continue
            case "file":
                tokens.append("file")
                before = "path"
                continue
            case "using":
                tokens.append("use")
                before = "path"
                continue
            case "flags":
                tokens.append("flags")
                before = "flag"
                continue

    # 'before' is global and carries between lines. Reset it here, or the next
    # line's first word would be read as a flag instead of a group name.
    before = ""
    execute(tokens, base_dir)
    
def execute(tokens: list[str], base_dir: Path):
    for i, iop in enumerate(tokens):
        match iop:
            case "inc":
                if tokens[i+1] == "dir":
                    inc_for = tokens[i-1]
                    include_dir = tokens[i+2].removeprefix("STR")
                    abs_dir = str(base_dir / include_dir[1:-1])
                    CC: CompileContainer = CompileContainers.get(inc_for)
                    # Dedupe the same way files and flags are deduped: a root
                    # .pbs is read both by scan_project_dir() and by 'using', so
                    # without this the same -I lands twice on every command.
                    if abs_dir in CC.inc_dirs:
                        output(f"'{inc_for}' Skipping duplicate directory {abs_dir}")
                        continue
                    output(f"'{inc_for}' Including Directory {abs_dir}")
                    CC.inc_dirs.append(abs_dir)
                    if abs_dir not in included_directories:
                        included_directories.append(abs_dir)
                    continue
                elif tokens[i+1] == "file":
                    inc_for = tokens[i-1]
                    include_file = tokens[i+2].removeprefix("STR")
                    abs_file = (base_dir / include_file[1:-1]).resolve()
                    CC: CompileContainer = CompileContainers.get(inc_for)
                    # DEDUPE. scan_project_dir() reads every .pbs sitting in the
                    # project root on its own, and a file can ALSO be pulled in by
                    # 'using'. Listing the same source twice puts the same .o on the
                    # link line twice -> "multiple definition of ...". One source
                    # file is one object, whichever route reached it.
                    if abs_file in included_files:
                        output(f"'{inc_for}' Skipping duplicate {abs_file}")
                        continue
                    output(f"'{inc_for}' Including File {abs_file}")
                    # Also record the file on its group. The flat list is still
                    # used for the link line, but compiling is per group so each
                    # file gets ITS OWN group's flags (see the build phase).
                    CC.inc_files.append(abs_file)
                    included_files.append(abs_file)
            case "flags":
                # 'flags' applies to the group named before it. Every following
                # FLG token belongs to that group. Nothing global - a flag set in
                # nri.pbs must never leak into Engine.pbs.
                flag_for = tokens[i-1]
                CC: CompileContainer = CompileContainers.get(flag_for)
                for tok in tokens[i+1:]:
                    if not tok.startswith("FLG"):
                        break
                    flag = tok.removeprefix("FLG").strip('"')
                    # Dedupe: a root .pbs is read both by scan_project_dir() and by
                    # 'using', so without this the same flag lands twice.
                    if flag not in CC.flags:
                        CC.flags.append(flag)
                output(f"'{flag_for}' Flags: {CC.flags}")
            case "use":
                next_file: str = tokens[i+1].removeprefix("STR")[1:-1]
                output(f"Using '{next_file}'")
                reader((base_dir / next_file).resolve())
    

scan_project_dir()

output("Building Started")

# ---------------------------------------------------------------------------
# BUILD PHASE 1 - compile, one file at a time
# ---------------------------------------------------------------------------
# Why per file and not one big g++ command: a flag belongs to a GROUP, and a
# group belongs to a FILE. nri.pbs says -std=c++17; Engine.pbs says
# -std=c++26 -freflection. If both were one command, one of them would lose.
# So each file is compiled on its own with ITS group's flags, then the .o files
# are linked in phase 2.
#
# -std is a per-translation-unit flag. It is not a link flag, and there is no
# project-wide standard - which is exactly what makes mixing standards safe.
# The linker cannot tell what -std a .o came from.
#
# .c files use gcc, not g++: PBS used to pass everything to g++, which compiles
# .c as C++, and SDL dies on that (int *p = malloc(...) is an error in C++).
import os
import hashlib

obj_dir = Path("Compiled/obj").resolve()
obj_dir.mkdir(parents=True, exist_ok=True)

link_inputs = []
archives = []
compile_failed = False

for each in included_files:
    # A .o or .a handed to us directly (glad.o, libSDL3.a) is already built -
    # link it as-is, do not try to compile it.
    if each.suffix == ".o":
        link_inputs.append(each)
        output(f"Linking prebuilt object {each}")
        continue
    if each.suffix == ".a":
        archives.append(each)
        output(f"Linking prebuilt archive {each}")
        continue

    CC: CompileContainer = None
    for cc in CompileContainers.values():
        if each in cc.inc_files:
            CC = cc
            break

    # A .c file is C, not C++. gcc, and none of the group's C++ flags.
    if each.suffix == ".c":
        compiler = ["gcc"]
        flags = [f for f in (CC.flags if CC else []) if not f.startswith("-std=")]
    else:
        compiler = ["g++"]
        flags = CC.flags if CC else []

    # .o name is a hash of the source path, so a file in any subfolder gets a
    # unique name and two same-named files cannot collide.
    digest = hashlib.sha1(str(each).encode()).hexdigest()[:16]
    obj = obj_dir / f"{each.stem}_{digest}.o"

    # mtime cache: skip the compile if the .o is newer than its source.
    if obj.exists() and obj.stat().st_mtime >= each.stat().st_mtime:
        link_inputs.append(obj)
        continue

    command = compiler + ["-c", str(each), "-o", str(obj)]
    command += flags
    for d in included_directories:
        command.append(f"-I{d}")

    output(f"Compiling {each.name} ({compiler[0]}{' ' + ' '.join(flags) if flags else ''})")
    if run(command, file_name, "a") != 0:
        output(f"FAILED to compile {each}")
        compile_failed = True
        continue
    link_inputs.append(obj)

# ---------------------------------------------------------------------------
# BUILD PHASE 2 - link
# ---------------------------------------------------------------------------
# ORDER MATTERS, and there are two rules here.
#
# 1. Objects first, then archives, then system libraries.
#    A static archive only contributes objects for symbols that are STILL
#    UNRESOLVED when the linker reaches it. libSDL3.a must therefore come AFTER
#    every .o, or you get "undefined reference to SDL_Init".
#
# 2. A library that SDL needs must come AFTER libSDL3.a, for the same reason -
#    SDL's own objects reference -ldl, -lpthread and friends.
if not compile_failed:
    output("Linking")

    command = ["g++"]
    for each in link_inputs:
        command.append(str(each))

    # Archives after every object, before the system libraries.
    for each in archives:
        command.append(str(each))

    for each in required_libraries:
        command.append(f"-l{each}")

    for each in included_directories:
        command.append(f"-I{each}")

    command.append("-o")
    command.append("bin/PrimeEngine")
    error = run(command, file_name, "a")
else:
    error = 1

if error == 0:
    output("Starting Engine Within (DEBUG) Mode")

    run(['./bin/PrimeEngine'], f"{file_name}")
else:
    output("Error Compiling")