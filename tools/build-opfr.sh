#!/bin/bash
# ---------------------------------------------------------------------------
# build-opfr.sh - builds bin/OPFRTest, the OPFR benchmark harness.
# ---------------------------------------------------------------------------
# WHY A SCRIPT AND NOT A .pbs FILE:
# PBS reads every root .pbs, merges the groups and links ONE binary. Adding an
# opfr.pbs would put the harness's main() on the same link line as the engine's
# main.cpp, and there can only be one main(). So the harness builds separately.
#
# WHAT IT LINKS AND WHY IN THIS ORDER:
# the same rule as PBS's own link step - objects, then the SDL archive, then the
# system libraries. A static archive only supplies symbols that are still
# unresolved when the linker reaches it, so libSDL3.a has to come after the
# objects and the libraries SDL needs have to come after the archive.
#
# WHY -O2: the harness is a benchmark. At -O0 the CPU-side partitioning would
# dominate and the numbers would measure the compiler, not the design.
#
# USAGE: tools/build-opfr.sh            (build only)
#        tools/build-opfr.sh --run 1    (build, then run scene 1)

set -e
cd "$(dirname "$0")/.."

OUT=bin/OPFRTest
mkdir -p bin

# Same warning set as the engine, so harness code is held to the same bar.
FLAGS=(-std=c++26 -O2 -Wall -Wextra
       -ITest/OPFR
       -Ithird_party/glad/include
       -Ithird_party/SDL/include)

SOURCES=(Test/OPFR/main.cpp
         Test/OPFR/Common.cpp
         Test/OPFR/Forward.cpp
         Test/OPFR/ForwardPlus.cpp
         Test/OPFR/Deferred.cpp
         Test/OPFR/OPFR.cpp
         Test/OPFR/Shared.cpp
         Test/OPFR/Scene.cpp
         Test/OPFR/Gpu.cpp)

# glad.o is a prebuilt object and comes before the archive, like every other
# object; bin/Glad/glad.o is the one PBS also links.
OBJECTS=(bin/Glad/glad.o)

# SDL's own objects reference these, so they follow the archive.
LIBS=(-ludev -lwayland-client -lwayland-egl -lwayland-cursor -lxkbcommon
      -ldecor-0 -lGL -lEGL -lX11 -lXext -lXcursor -lXi -lXrandr -lXfixes
      -lpthread -lm -ldl)

echo "Building $OUT"
g++ "${FLAGS[@]}" "${SOURCES[@]}" "${OBJECTS[@]}" \
    third_party/SDL/build-linux/libSDL3.a \
    "${LIBS[@]}" \
    -o "$OUT"

echo "Built $OUT"

if [ "$1" = "--run" ]; then
    shift
    echo "Running: $OUT $*"
    exec "./$OUT" "$@"
fi
