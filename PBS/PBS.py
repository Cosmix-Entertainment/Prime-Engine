#!/usr/bin/env python3

from datetime import datetime

from pathlib import *

import subprocess

import platform

required_libraries = ["wayland-client", "wayland-egl", "EGL", "decor-0"]

project_dir: Path = None

included_directories = []

included_files = []

ANSI_CYAN = '\033[36m'
ANSI_RESET = '\033[0m'
def get_timestamp():
    now = datetime.now()
    return now.strftime("%I:%M:%S.%f")[:-3] + now.strftime(" %p")

def output(log: str):
    print(f"[{get_timestamp()}]{ANSI_CYAN} [Prime Build System] [INFO] [{log}]{ANSI_RESET}")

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

output("Building Started")

command = ["g++"]

for each in included_files:
    command.append(f"{each}")

for each in required_libraries:
    command.append(f"-l{each}")

for each in included_directories:
    command.append(f"-I{each}")

command.append("-o PrimeEngine")
error = subprocess.run(command)

if error.returncode == 0:
    output("Starting Engine Within (DEBUG) Mode")
    subprocess.run(['./PrimeEngine'])
else:
    output("Error Compiling")