# SDL3 GPU triangle proof

Standalone, engine-free proof that the SDL3 GPU path works on this machine
before anything in `Engine/` is migrated to it.

## Why it exists

The Wayland/EGL path is being replaced by SDL3 + SDL_GPU. That swap is
all-or-nothing (SDL_GPU has no OpenGL path), so this program proves the risky
half in isolation: window -> GPU device -> SPIR-V shaders -> pipeline ->
vertex buffer -> render pass -> pixel readback.

## Build and run

    slangc triangle.slang -target spirv -entry vsMain -stage vertex   -o tri_vs.spv
    slangc triangle.slang -target spirv -entry fsMain -stage fragment -o tri_fs.spv
    g++ -std=c++26 proof.cpp -lSDL3 -o proof
    ./proof

`slangc` needs its own bin directory on PATH and its lib directory on
LD_LIBRARY_PATH, or it fails with "failed to load downstream compiler
'spirv-opt'". On this machine that is the VulkanSDK bin/lib pair.

## Result

    hist: white=31250 bg=218750 other=0
    PIXEL PROOF: 31250 non-background px of 250000
    centre pixel (BGRA) = B=255 G=255 R=255 A=255

31250 / 250000 = 12.5%, which matches the triangle's area exactly.

## The two traps that cost the most time

1. **Descriptor sets.** SDL3 GPU requires uniform buffers in `DescriptorSet 1`
   for vertex shaders (set 3 for fragment). Slang's plain `uniform float4x4`
   emits `DescriptorSet 0`, so `SDL_PushGPUVertexUniformData` silently does
   nothing and the matrix reads as zero - the triangle collapses to a
   degenerate point and NOTHING draws, with no SDL error. Fix:

       [[vk::binding(0, 1)]]              // binding 0, descriptor set 1
       ConstantBuffer<GlobalParams> globalParams;

   `[[vk::binding]]` on a plain `uniform` is IGNORED (only a warning); use
   `ConstantBuffer<T>`.

2. **BGRA.** The Vulkan swapchain format here is B8G8R8A8_UNORM, so readback
   bytes are B,G,R,A - not R,G,B,A. A clear colour of (0, 0.3, 0.4) arrives as
   B=102 G=76 R=0.
