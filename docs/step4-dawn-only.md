# Step 4 — Dawn Only

**Status: COMPLETE, 2026-11-23.**

```
=== DAWN (the only backend) ===
Mesh 1 mean brightness 47.6
Mesh 2 mean brightness 27.8
GIZMO: with=5961 without=5916 difference=45 (distinct brightness 141)
Frame 20: PIXELS 5916, distinct brightness values 140
Frame 60: PIXELS 5916, distinct brightness values 140
crash markers: 0 / dawn errors: 0
```

Identical to the pre-Step-4 baseline. On **native Wayland**
(`Surface from 'wayland' (wayland)`).

---

## What was removed

| Removed | Why |
|---|---|
| `Engine/Rendering/GPU/SDL/GPU_SDL.cpp` (753 lines) | The second backend. Dawn is the only renderer now |
| `GPUBackend` enum + `primeGPUBackend()` | No runtime switch left to make |
| `PRIME_GPU_BACKEND` env var | Same |
| `SDLApp app` global (GPU device, `running`) | No SDL_GPUDevice exists any more |
| `gColorFormat` / `gDepthFormat` globals | `ShaderProgram` reads formats from the device |
| `primeSDLGPUDevice()` / `primeSDLSwapchainFormat()` / `primeSDLDepthFormat()` | The seam accessors to SDL's globals |
| `end_depth_prepass()` | No prepass split in the Dawn path |
| `FrameContext::commandBuffer` / `::renderPass` | The last two raw SDL handles |
| `struct SDL_GPUCommandBuffer;` / `struct SDL_GPURenderPass;` | Forward declarations for types nobody uses |
| `app.running = true` in `main.cpp` | Dead: nothing ever read it (the loop uses `PRuntimeInfo::EngineRunning`) |
| ~590 lines from `Window_Exposed.cpp` | Five duplicated SDL probe bodies |

**Renames:** `init_sdl_gpu()` → `init_platform()`, `cleanup_sdl()` → `cleanup_platform()`.
The platform no longer creates a GPU device — Dawn owns the GPU. The name now
says what it does.

**Result:** no engine header outside `Engine/Platform/` names an SDL GPU type, and
no engine `.cpp` contains a single line of SDL_GPU code. 41 headers compile clean
under `clang++ -std=c++26`.

## The seam survives the backend

`GPU.cpp` still forwards to `namespace Prime::GPU::Dawn` rather than defining the
seam names directly. Two reasons:

1. `GPU_Dawn.cpp` includes `<webgpu/webgpu_cpp.h>`. Keeping its definitions in a
   namespace means `GPU.hpp` stays free of Dawn types, so including the seam does
   not drag WebGPU into every file.
2. A second backend later (a null backend for tests, a compute-only one) is then
   additive — a new namespace plus a few forwarders, not a rewrite of every call
   site.

The cost is one call, no branch. Inlined at `-O2`, a handful of instructions at
`-O0` against GPU work measured in milliseconds.

## What the prepass means now

The Dawn path records **one colour+depth pass**. A prepass is an optimisation, not
a correctness requirement: it skips the fragment shader on hidden fragments, but
the picture is the same either way — which is exactly what the identical pixel
counts show.

Two things were kept rather than deleted, and both now say so honestly:

- **`Window::depthPrepassEnabled`** and `TLWindow::depthPrepassEnabled()` — the
  flag a prepass will hang off when it is added back.
- **`PRIME_NO_PREPASS`** — now logs *"the Dawn path has no prepass to disable"*
  rather than the old *"PREPASS OFF"*, which would have been a lie. A switch that
  claims to change something it does not change costs hours of debugging.

`Mesh` still owns a depth-only pipeline and picks between its two pipelines on
`depthAlreadyWritten`. The Dawn path always sets that flag true, so the depth
pipeline is built but never bound — kept because adding the prepass back means
flipping the flag for the first walk, not rewriting `Mesh::draw`.

## The lesson this step confirms

Step 3's bug was **SDL-shaped guards**: checks written for one backend that
silently delete the other. Step 4 is the other half of that lesson — once the
guards are backend-neutral, deleting a backend is mostly *deletion*. The
interesting work was never in the renderer; it was in the checks around it.

The proof that the seam was honest is that removing 753 lines of backend changed
**zero pixels**.

## What is still open

- **The prepass.** An optimisation, deliberately not yet implemented for Dawn.
- **Bind groups are created per draw.** Correct, but not free. A real
  implementation caches them per pipeline and only varies the dynamic offset.
- **`ShaderProgram::create()` takes colour/depth formats it ignores** — it reads
  them from the device instead. The parameters are `(void)`-cast with a comment.
  Tidying that signature is small but touches every caller.
