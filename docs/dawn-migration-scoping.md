# Dawn Migration — Scoping

Written 2026-11-23. Based on measured facts from this machine, not estimates from memory.

---

## 1. Why Dawn is the right call

**Your Vulkan 1.0 claim is correct.** Verified in SDL's own source
(`release-3.4.x`, `src/gpu/vulkan/SDL_gpu_vulkan.c`):

```c
appInfo.apiVersion = features->usesCustomVulkanOptions
                         ? features->desiredApiVersion
                         : VK_MAKE_VERSION(1, 0, 0);
```

SDL_GPU requests **Vulkan 1.0** by default, and genuinely uses the 1.0 API:
`vkCreateRenderPass`, `vkCmdBeginRenderPass`, `vkCmdPipelineBarrier`,
`vkQueueSubmit`. It has **zero** occurrences of `vkCmdPipelineBarrier2`,
`vkCmdBeginRendering`, or `vkQueueSubmit2` — no dynamic rendering, no
synchronization2. Two extensions total.

**Dawn requires Vulkan 1.1** (`src/dawn/native/vulkan/BackendVk.h:53`):
```c
inline constexpr uint32_t kRequiredVulkanVersion = VK_API_VERSION_1_1;
```

So the "more modern API" argument is real and measured.

The other two arguments are also real:

- **Web support.** WebGPU is the browser GPU standard. Dawn is its reference
  implementation, and the same API runs in a browser via `webgpu.h`. Prime-Engine
  could target the web without a second renderer.
- **Flexibility.** WebGPU is a well-specified, explicit API with a large
  ecosystem (Dawn, wgpu, browser implementations). SDL_GPU is younger and
  narrower.

---

## 2. The hard constraint nobody mentions

**WebGPU has no push constants.**

Verified: `dawn.json` (Dawn's own API definition) contains no `pushConstant`
member anywhere. WebGPU's uniform path is bind groups + `queue.writeBuffer`,
with dynamic offsets for per-draw variation.

This matters directly, because Prime-Engine pushes uniforms **per draw**:

```cpp
SDL_PushGPUVertexUniformData(ctx->commandBuffer, 0, ctx->viewProjection->m, 16*sizeof(float));
```

Every mesh, every gizmo, every depth-prepass draw does this. That pattern does
not exist in WebGPU. The replacement is:

- one uniform buffer holding **all** per-object data for the frame, plus
- a **dynamic offset** per draw (`has dynamic offset = true` in the bind group
  layout), so each draw reads a different slice.

This is a real architectural change, not a rename. It also has an alignment
requirement (`minUniformBufferOffsetAlignment`, typically 256 bytes), so a
48-byte light block becomes a 256-byte slot — a detail that must be handled or
the data lands at the wrong offset.

---

## 3. What has to change

Measured on the current tree:

| | Count |
|---|---|
| Files touching `SDL_` | 11 |
| Total SDL symbol occurrences | 479 |
| **GPU-related** occurrences | **422** |
| Distinct SDL symbols | 111 |
| Lines in the 5 GPU-heavy files | 2228 |
| Shaders (`.slang`) | 3 |

So **88% of the SDL surface is GPU**, and the windowing/input 12% stays on SDL
(window creation, `SDL_GetKeyboardState`, `SDL_GetRelativeMouseState`, event
pump). Dawn does not replace windowing — you still need SDL or GLFW for a
window and an input loop. So the migration is **SDL windowing + Dawn GPU**, not
"drop SDL".

### The five files that carry the work

| File | Lines | What it does |
|---|---|---|
| `Engine/Exposed/BuiltIn/Window_Exposed.cpp` | 910 | Render pass, swapchain, debug readbacks, gizmo |
| `Engine/Exposed/BuiltIn/Mesh/Mesh.cpp` | 403 | Per-draw uniform pushes, pipeline binding |
| `Engine/Rendering/ShaderProgram.cpp` | 377 | Pipeline creation, shader stages, uniform counts |
| `Engine/Core/Resources/MeshResource.cpp` | 278 | Buffer creation, transfer-buffer upload dance |
| `Engine/Platform/SDL/platform.cpp` | 260 | Device, window, frame begin/end |

### The API translation table

| SDL_GPU | WebGPU | Difficulty |
|---|---|---|
| `SDL_CreateGPUDevice` | `wgpu::Instance::RequestAdapter` + `RequestDevice` | Medium — async callbacks |
| `SDL_CreateGPUBuffer` | `device.createBuffer` | Easy |
| `SDL_CreateGPUTransferBuffer` + `Map` + `UploadToGPUBuffer` | `queue.writeBuffer` (no staging needed) | **Easier** — Dawn removes the staging dance |
| `SDL_MapGPUTransferBuffer` + `DownloadFromGPUTexture` | `buffer.mapAsync` + `copyTextureToBuffer` | Medium — async mapping |
| `SDL_CreateGPUTexture` | `device.createTexture` | Easy |
| `SDL_CreateGPUShader` | `device.createShaderModule` | Easy |
| `SDL_CreateGPUGraphicsPipeline` | `device.createRenderPipeline` | **Harder** — explicit bind group layouts |
| `SDL_BeginGPURenderPass` | `encoder.beginRenderPass` | Easy |
| `SDL_BindGPUGraphicsPipeline` | `pass.setPipeline` | Easy |
| `SDL_BindGPUVertexBuffers` / `IndexBuffer` | `pass.setVertexBuffer` / `setIndexBuffer` | Easy |
| `SDL_DrawGPUIndexedPrimitives` | `pass.drawIndexed` | Easy |
| `SDL_DrawGPUPrimitives` | `pass.draw` | Easy |
| `SDL_PushGPUVertexUniformData` | **bind group + dynamic offset** | **Hard — architectural** |
| `SDL_PushGPUFragmentUniformData` | same | **Hard — architectural** |
| `SDL_AcquireGPUSwapchainTexture` | `surface.getCurrentTexture` | Medium |
| `SDL_SubmitGPUCommandBuffer` | `queue.submit` | Easy |
| `SDL_WaitForGPUFences` | `queue.onSubmittedWorkDone` + callbacks | Medium — async |

**Good news:** the engine uses **no compute passes, no indirect draws, and no
storage buffers** (the single `num_storage_buffers = 0` is a zero). So the
migration is confined to the graphics path. Nothing needs compute plumbing.

**Good news:** Slang targets **WGSL** (`slangc -target wgsl` is supported), so
the three shaders survive with a target change, not a rewrite.

---

## 4. Getting Dawn on this machine

There is **no Dawn package for Fedora 44** (`dnf list --available` returns
nothing), and no prebuilt library anywhere on the system.

Three routes:

### Route A — vcpkg (recommended)
`vcpkg` has an official Dawn port (`20261111.144539`). Its manifest **enables
Vulkan, GL, GLES, Wayland and X11 as default features on Linux**, which is
exactly what this machine needs.

```
dependencies: abseil, vcpkg-cmake, vcpkg-cmake-config, vcpkg-get-python-packages
```

Cost: builds abseil + Dawn from source. Dawn is **535 MB** of checkout and
**115,191 lines** of native backend source. Expect **30–60 minutes** on this
machine for a first build, then cached.

### Route B — build Dawn from a `gclient` checkout
More control (can enable exactly the backends wanted), but needs `depot_tools`
and `gclient sync` — the plain `git clone` leaves `third_party/abseil-cpp`
**empty** (verified: 0 files), so a naive clone cannot build.

### Route C — the Python `webgpu` package (1.8.0 on PyPI)
Not viable: it is a Python binding, not a C++ library to link against.

**Prerequisites are all present:** Vulkan SDK 1.4.309.0, cmake, ninja, python3,
git, 684 GB free on `/home`.

---

## 5. Recommended order

Do this in steps that each end in a **green build and a verified frame**. Do
not attempt a big-bang rewrite — the engine's whole value is that you can
follow every line, and a rewrite you cannot debug violates that.

### Step 0 — Prove Dawn works here before touching the engine
Standalone program, no engine code: request an adapter, create a device, draw
one triangle to an offscreen texture, read the pixels back, print the count.
**Gate: a non-zero pixel count.** If this fails, stop — the migration is not
viable and no engine work should start.

### Step 1 — Build the GPU abstraction seam
Introduce `Engine/Rendering/GPU/` with a small interface the engine talks to
instead of SDL_GPU directly. **Keep SDL_GPU as the first implementation.** This
is the key move: it lets the engine keep rendering (and keep being verifiable)
while Dawn is developed beside it.

Concretely, the seam needs about eight concepts:

- `Device` — create/destroy, get queue
- `Buffer` — create, write, release
- `Texture` — create, release, read back
- `ShaderModule` — create from SPIR-V or WGSL
- `Pipeline` — create, bind
- `Pass` — begin, end, set pipeline/buffers, draw
- `UniformSlot` — **the hard one**; abstract "push per-draw data" so both
  backends can implement it their own way
- `Swapchain` — acquire, present

### Step 2 — Implement the seam for Dawn
Add `Engine/Rendering/GPU/Dawn/`. Because the seam exists, this is additive —
the SDL path still builds and still proves the frame.

**Gate: the same pixel-count test passes on both backends.** The existing
`debugCountFramePixels` is exactly the tool for this: run it against SDL, then
against Dawn, and require the numbers to agree.

### Step 3 — Switch the default, keep SDL as fallback
One flag: `PRIME_GPU_BACKEND=dawn|sdl`. Both must produce the same pixels. Only
when they agree on several scenes does Dawn become the default.

### Step 4 — Only then, remove SDL_GPU
Windowing and input stay on SDL.

---

## 6. What this costs, honestly

- **First Dawn build:** 30–60 minutes (one-off, then cached).
- **The seam (Step 1):** the largest single piece. Roughly 400–600 lines of new
  code that changes nothing visible — pure structure.
- **Dawn backend (Step 2):** the five GPU-heavy files' logic re-expressed.
  The staging-buffer dance gets **simpler**; bind groups and the uniform
  rewrite get **harder**.
- **Uniform rewrite:** the deepest change. Per-draw pushes become one frame
  buffer plus dynamic offsets, with 256-byte alignment. Every `pushMatrix` and
  `pushLight` call site changes.
- **Shaders:** small. `-target spirv` becomes `-target wgsl`.

**What does not change:** all the maths, the scene graph, the transform
composition, the frustum culling, the binding system, the reflection, the
resource cache. Those are the engine; the GPU backend is a layer underneath.

---

## 7. What I would want you to decide before starting

1. **Is Web support an actual goal, or a nice-to-have?** It is Dawn's strongest
   argument. If it is real, the migration is justified on its own. If it is
   speculative, weigh it against the cost above.
2. **Do you want the seam first (Step 1), or a Dawn spike first (Step 0)?**
   I recommend Step 0, then Step 1 — prove viability, then build the structure.
3. **Should the seam live under `Engine/Rendering/GPU/`?** That matches your
   concept-based folder style and keeps SDL windowing clearly separate.

---

## 8. Summary

| Question | Answer |
|---|---|
| Is SDL_GPU really Vulkan 1.0? | **Yes**, verified in source |
| Does Dawn use a newer API? | **Yes**, requires Vulkan 1.1 |
| Is Dawn available here? | **Not installed**; vcpkg port works on Linux |
| Does the engine use compute/indirect? | **No** — graphics only |
| Do the shaders survive? | **Yes** — Slang targets WGSL |
| What is the hardest part? | **Per-draw uniforms** — WebGPU has no push constants |
| What stays? | Windowing + input on SDL; all engine logic untouched |
| What is the risk? | Building Dawn; and losing the "I can read every line" property if done as a big bang |

The migration is **viable and justified** on your arguments. The correct
approach is the seam in Step 1, which keeps the engine working and verifiable
throughout — and gives you a fallback if Dawn disappoints.
