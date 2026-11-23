# Step 1 — The GPU Seam

**Status: complete, 2026-11-23. The engine renders through the seam.**

---

## What the seam is

`Engine/Rendering/GPU/GPU.hpp` — one interface the engine talks to instead of
talking to SDL_GPU. The engine now names `Prime::GPU::*`; the SDL backend
(`Engine/Rendering/GPU/SDL/GPU_SDL.cpp`) implements it.

The point is not abstraction for its own sake. It is that **a second backend
becomes additive**: Dawn is written beside the SDL one, while the engine keeps
rendering and keeps being verifiable. A migration that swaps the renderer in one
commit cannot be debugged — when nothing appears you cannot tell whether it is
the pipeline, the binding, the uniform, or the draw.

## The eight concepts

| Concept | What it is |
|---|---|
| `Device` | the GPU connection; reports the swapchain and depth formats |
| `Buffer` | vertex/index data in VRAM |
| `Texture` | a render target or sampled image |
| `ShaderModule` | compiled SPIR-V |
| `Pipeline` | fixed-function state + shaders, baked at creation |
| `Pass` | one render pass: pipeline, buffers, uniforms, draws |
| `Swapchain` | the window's presentable images (declared; not yet used) |
| — | uniform handling is a `Pass` method, see below |

## The hard part: uniforms

SDL_GPU pushes uniform data per draw:

```cpp
SDL_PushGPUVertexUniformData(cmd, slot, data, size);
```

WebGPU has **no push constants**. The same effect needs a uniform buffer holding
every draw's data for the frame plus a **dynamic offset** per draw. So the seam
exposes the push-shaped call and each backend implements it as it must:

- **SDL** → forwards straight to `SDL_PushGPU*UniformData`. Nothing to do.
- **Dawn** (later) → appends bytes to a frame-wide ring buffer, records the
  offset, binds it at draw time. The 256-byte alignment rule lives *inside* the
  backend, so no engine call site needs to know about it.

## What changed in the engine

| File | Before | After |
|---|---|---|
| `ShaderProgram.h` | held `SDL_GPUDevice*`, 2×`SDL_GPUShader*`, `SDL_GPUGraphicsPipeline*` | holds seam objects only |
| `ShaderProgram.cpp` | 377 lines of SDL pipeline setup | builds a `PipelineDesc` and calls `createPipeline` |
| `MeshResource.hpp/.cpp` | `SDL_GPUBuffer*`, ~120 lines of staging dance | `GPU::Buffer*`, two `createBuffer` calls |
| `Mesh.cpp` | SDL pipeline bind, buffer binds, uniform pushes | `pass->setPipeline` / `setVertexBuffer` / `pushUniform` / `drawIndexed` |
| `Window_Exposed.cpp` | raw `SDL_GPURenderPass*` | wraps it into `Prime::GPU::Pass*` |
| `FrameContext` | `SDL_GPUCommandBuffer*`, `SDL_GPURenderPass*` | + `Prime::GPU::Pass* gpuPass` |

**SDL references in engine headers outside the platform layer: 44 → 4.** The
four left are `FrameContext`'s two forward-declared handles, scheduled for
removal in Step 3.

## The staging asymmetry, and why the seam hides it

SDL_GPU cannot write a GPU buffer directly: data goes through a CPU-visible
transfer buffer and a copy pass — create buffer, create transfer, map, memcpy,
unmap, acquire command buffer, begin copy pass, upload, end, submit, release.

Dawn has `queue.writeBuffer` and needs none of that.

The seam's signature takes **plain bytes** and says nothing about staging, which
is exactly what lets the two backends differ. `MeshResource::upload` went from
~120 lines to two calls; the dance still happens, but inside the SDL backend.

## Wrapping an already-open pass

The platform layer owns the command buffer, the swapchain texture and the depth
texture, so it opens the render pass. The seam must not take that over —
windowing is not a GPU concern. So `wrapPass(device, backendPass,
backendCommandBuffer)` hands the backend the pass the platform already opened and
returns a neutral object. `releasePass` frees the wrapper **without** ending the
pass, because the platform closes what it opened.

## The bug that found: a deadlock disguised as a measurement

Every readback helper (`debugCountFramePixels`, `debugMeanBrightnessOf`,
`debugScreenBoundsOf`, `debugCountDrawnPixels`) builds its own `FrameContext`
with raw handles. They knew nothing about the seam's pass, so `ctx.gpuPass`
stayed null, every `Mesh::draw()` returned early, the pass recorded **nothing**,
and `SDL_WaitForGPUFences` waited forever on an empty submission.

**The engine hung at frame 20 and the probe looked like it was measuring pixels.**

Five sites needed wrapping. Found by disabling the probe (`PRIME_NO_PROBE=1`):
the engine ran fine without it, which located the hang in the probe rather than
the draw path.

**Lesson: a helper that builds its own context can silently bypass a new
required field.** The seam added `gpuPass`; five hand-built contexts were not
updated; nothing failed loudly.

## Verified

```
[GPU] [SDL] [Device ready (colour format 0, depth format 2)]
[GPU] [triangle] [Pipeline built]
[GPU] [depth_prepass] [Pipeline built]
[Main] [Mesh 1 mean brightness 47.6]     (pre-seam frozen baseline: 48.0)
[Main] [Mesh 2 mean brightness 27.8]
[Main] [Frame 20: PIXELS 5916, distinct brightness values 140]
```

All 33 engine headers **CLEAN** under `clang++ -std=c++26 -IEngine`.

## Two build-system lessons

1. **`main.pbs` gained `include directory "Engine/"`.** A relative include like
   `../GPU/GPU.hpp` resolves against the *including* file's directory, so the
   same header breaks when reached from a different place. A root-relative
   `#include "Rendering/GPU/GPU.hpp"` works from any depth.

2. **The PBS tokenizer maps WORDS, not internal tokens.** `include` → `inc`,
   `directory` → `dir`. Writing `inc dir "Engine/"` silently produced no include
   directory at all, because `inc` and `dir` match no case and are dropped. The
   source line must be `include directory "Engine/"`.

   Also: **PBS has no comment syntax.** Every space-separated token is parsed, so
   `//` comments become garbage tokens and crash the parser.

## What is next (Step 2)

Implement the seam for Dawn at `Engine/Rendering/GPU/Dawn/`. Because the seam
exists, that is **additive** — the SDL path still builds and still proves the
frame.

**Gate: `debugCountFramePixels` returns the same number on both backends.**

Known work in Step 2:
- Uniform handling: bind groups + dynamic offsets + 256-byte alignment.
- Window surface integration (Dawn needs an `SDL_Window` to make a surface).
- Depth targets (the gate only proved colour).
- Swapchain presentation.

Step 3 is `PRIME_GPU_BACKEND=dawn|sdl` and removing `FrameContext`'s raw SDL
handles. Step 4 removes SDL_GPU entirely; windowing and input stay on SDL.
