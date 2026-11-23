#!/bin/bash
# Build and run the Step 0 Dawn viability gate.
#
# THE LINK LINE IS THE FRAGILE PART. Dawn is a static library that pulls in
# abseil, so every absl_*.a must be linked inside --start-group/--end-group -
# abseil's pieces reference each other circularly, and a single pass leaves
# unresolved symbols.
#
# VCPKG_ROOT points at the vcpkg checkout. Override it if yours is elsewhere.
set -e
VC="${VCPKG_ROOT:-$HOME/vcpkg}/installed/x64-linux"

if [ ! -f "$VC/include/webgpu/webgpu_cpp.h" ]; then
    echo "Dawn not found at $VC"
    echo "Install it with:  $HOME/vcpkg/vcpkg install dawn[x11,vulkan]:x64-linux"
    exit 1
fi

ABSL=$(ls "$VC"/lib/libabsl_*.a | sed 's|.*/lib||;s|\.a$||' | sed 's/^/-l/' | tr '\n' ' ')

g++ -std=c++20 dawn_proof.cpp \
    -I"$VC/include" -L"$VC/lib" \
    -Wl,--start-group -lwebgpu_dawn $ABSL -lvulkan -Wl,--end-group \
    -lpthread -ldl \
    -o dawn_proof

echo "Built dawn_proof"
