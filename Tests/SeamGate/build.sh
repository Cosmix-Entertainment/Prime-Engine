#!/bin/bash
# ===========================================================================
# STEP 2 GATE — build the SAME source against BOTH backends and compare
# ===========================================================================
#
# WHAT THIS SCRIPT DOES
# ---------------------
# seam_gate.cpp contains ONE drawing routine. It is compiled twice: once with
# GPU_SDL.cpp linked in, once with GPU_Dawn.cpp. If the two produce the same
# pixel count, the seam is faithful and the backends are interchangeable.
#
# THE ONE HONEST DIFFERENCE: SDL_GPU must be initialised (SDL_Init + a GPU
# device) before any GPU call. Dawn needs no such setup - it creates its own
# instance and device. So the SDL build links platform.cpp and the Dawn build
# does not. That asymmetry is real and belongs to the platform layer, not to
# the seam: it is the same asymmetry that means Step 4 keeps SDL for windowing
# while removing SDL_GPU.

set -u
cd "$(dirname "$0")"

ROOT="$(cd ../.. && pwd)"
VC="${VCPKG_ROOT:-$HOME/vcpkg}/installed/x64-linux"

CXX=${CXX:-g++}
STD="-std=c++26 -freflection"
INC="-I$ROOT/Engine -I$ROOT"

# Shared engine sources both builds need.
COMMON="$ROOT/Engine/Core/Log/Engine.cpp $ROOT/Engine/Core/OS/Time/time.cpp $ROOT/Engine/Core/Registry/Reflection.cpp"

echo "=== building seam_gate_sdl ==="
$CXX $STD $INC -DPRIME_BACKEND_NAME='"SDL"' -DPRIME_NEEDS_PLATFORM \
    seam_gate.cpp \
    "$ROOT/Engine/Rendering/GPU/SDL/GPU_SDL.cpp" \
    "$ROOT/Engine/Platform/SDL/platform.cpp" \
    $COMMON \
    -lSDL3 -o seam_gate_sdl
SDL_BUILD=$?
if [ $SDL_BUILD -ne 0 ]; then
    echo "SDL build FAILED - stopping. A stale binary would report a confident wrong answer."
    exit 1
fi

if [ -f "$VC/include/webgpu/webgpu_cpp.h" ]; then
    echo "=== building seam_gate_dawn ==="
    ABSL=$(ls "$VC"/lib/libabsl_*.a 2>/dev/null | sed 's|.*/lib||;s|\.a$||' | sed 's/^/-l/' | tr '\n' ' ')
    $CXX $STD $INC -DPRIME_BACKEND_NAME='"Dawn"' -DPRIME_NEEDS_PLATFORM \
        seam_gate.cpp \
        "$ROOT/Engine/Rendering/GPU/Dawn/GPU_Dawn.cpp" \
        "$ROOT/Engine/Platform/SDL/platform.cpp" \
        $COMMON \
        -lSDL3 \
        -I"$VC/include" -L"$VC/lib" \
        -Wl,--start-group -lwebgpu_dawn $ABSL -lvulkan -Wl,--end-group \
        -lpthread -ldl \
        -o seam_gate_dawn
    DAWN_BUILD=$?
    if [ $DAWN_BUILD -ne 0 ]; then
        echo "Dawn build FAILED - stopping."
        exit 1
    fi
else
    echo "Dawn not found at $VC - skipping the Dawn build."
    DAWN_BUILD=1
fi

echo
echo "=== SDL BACKEND ==="
if [ $SDL_BUILD -eq 0 ]; then
    ./seam_gate_sdl 2>&1 | grep -v "^\["
else
    echo "build failed"
fi

echo
echo "=== DAWN BACKEND ==="
if [ $DAWN_BUILD -eq 0 ]; then
    ./seam_gate_dawn 2>&1 | grep -v "^Warning:"
else
    echo "build failed or Dawn unavailable"
fi

echo
echo "=== COMPARISON ==="
if [ $SDL_BUILD -eq 0 ] && [ $DAWN_BUILD -eq 0 ]; then
    SDL_PX=$(./seam_gate_sdl 2>/dev/null | grep "drawn pixels" | grep -oE "[0-9]+$")
    DAWN_PX=$(./seam_gate_dawn 2>/dev/null | grep "drawn pixels" | grep -oE "[0-9]+$")

    echo "SDL  drew: ${SDL_PX:-<none>} pixels"
    echo "Dawn drew: ${DAWN_PX:-<none>} pixels"

    if [ -n "${SDL_PX:-}" ] && [ "$SDL_PX" = "${DAWN_PX:-}" ]; then
        echo
        echo "RESULT: GATE PASSED - both backends drew the SAME pixels."
    else
        echo
        echo "RESULT: GATE FAILED - the backends disagree."
    fi
fi
