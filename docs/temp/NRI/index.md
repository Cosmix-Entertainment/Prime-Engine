# NVIDIA NRI — User Documentation

Welcome to the user documentation for **NRI** (NVIDIA Render Interface), the low-level
graphics abstraction that Prime-Engine uses to talk to the GPU.

This documentation is written for people who want to *use* NRI in Prime-Engine — to add a
render pass, upload a mesh, write a compute shader, or debug why nothing appears on screen.
It is not a replacement for NVIDIA's own reference; it is the practical guide that tells you
what the pieces are, how they fit together, and which mistakes will cost you an afternoon.

> **Note:** This documentation targets **NRI v192** (`NRI_VERSION_DATE "12 November 2026"`),
> which is the version vendored at `third_party/NRI`. If you update the vendored copy, check
> `Include/NRI.h` for the version bump before trusting anything here.

---

## What NRI is

NRI is a **graphics API**, not a rendering engine and not a high-level "RHI" wrapper. It sits
one level above Vulkan, D3D12, D3D11, WebGPU and Metal, and exposes a single C-compatible
interface that maps almost directly onto those APIs.

The practical consequences:

- **You write the same code on every backend.** The same `CmdDrawIndexed` call becomes a
  Vulkan `vkCmdDrawIndexed`, a D3D12 `DrawIndexedInstanced`, or a D3D11 equivalent.
- **You are still responsible for the hard parts.** Memory, barriers, descriptor heaps,
  pipeline state, and synchronization are all yours to manage. NRI does not hide them.
- **Nothing is magic.** If a concept exists in Vulkan or D3D12, it very likely exists in NRI
  under a similar name. If it does not exist in either, NRI probably does not have it.

NRI's own header states the goal plainly:

> "a Graphics API, not RHI!"
> "generalization and unification of D3D12 and VK"
> "explicitness (providing access to low-level features of modern GAPIs)"

### Why Prime-Engine uses it

Prime-Engine's renderer targets modern, explicit APIs. Writing Vulkan directly means writing
Vulkan *only*; writing D3D12 directly means writing D3D12 *only*. NRI lets one renderer drive
both, and adds a validation layer you can switch on when things go wrong.

It also means the engine's renderer does not have to be rewritten if the platform changes —
the same command stream runs on Windows (D3D12), Linux (Vulkan) and macOS (Metal via MoltenVK).

### What NRI is *not*

| You might expect | Reality |
|---|---|
| A scene graph, materials, lights | None. NRI knows nothing about your scene. |
| Automatic barriers | None. You insert every barrier with `CmdBarrier`. |
| Automatic resource lifetime | None. You call `DestroyBuffer` when you are done. |
| Shader compilation | None. You hand NRI pre-compiled bytecode. |
| A window system | None. You give NRI a native window handle. |

---

## Documentation map

Read these in order if you are new. Each page is self-contained if you are looking something up.

| Page | What it covers |
|---|---|
| [Getting started](01-getting-started.md) | Building NRI, enumerating adapters, creating a device, first frame |
| [Core concepts](02-core-concepts.md) | Entities, interfaces, handles, results, optional fields |
| [Resources and memory](03-resources-and-memory.md) | Buffers, textures, views, the three memory levels |
| [Pipelines and shaders](04-pipelines-and-shaders.md) | Pipeline layout, descriptors, shaders, graphics pipeline state |
| [Command recording](05-command-recording.md) | Command allocators, command buffers, rendering, draws, copies |
| [Synchronization](06-synchronization.md) | Barriers, fences, queues, submission |
| [Swapchain and presentation](07-swapchain-and-present.md) | Native windows, swapchain creation, acquire and present |
| [Extensions](08-extensions.md) | Helper, Streamer, RayTracing, MeshShader, ImGui, LowLatency, Upscaler, Video |
| [Pitfalls](09-pitfalls.md) | The mistakes that cost real time, with the symptom each produces |
| [Quick reference](10-reference.md) | Cheat-sheet tables of every entity, enum and function group |

---

## The 30-second mental model

If you read nothing else, read this. Every NRI frame follows the same five beats:

```
1. Acquire a swapchain texture        SwapChainInterface::AcquireNextTexture
2. Record commands                    BeginCommandBuffer ... Cmd* ... EndCommandBuffer
3. Submit to a queue                  CoreInterface::QueueSubmit
4. Present the swapchain texture      SwapChainInterface::QueuePresent
5. Wait for the GPU when you must     CoreInterface::Wait / QueueWaitIdle
```

Everything else — creating buffers, building pipelines, allocating memory, writing barriers —
happens *around* those five beats, usually once at startup or once per asset.

---

## Where NRI lives in Prime-Engine

```
third_party/NRI/
├── Include/
│   ├── NRI.h                     Core interface, entities, command buffer
│   ├── NRIDescs.h                All descriptors and enums (the big one, ~2400 lines)
│   ├── NRIMacro.h                C/C++ naming macros
│   ├── NRI.hlsl                  HLSL helper macros for shaders
│   └── Extensions/               Optional interfaces (SwapChain, Helper, RayTracing, ...)
└── Source/
    ├── Creation/Creation.cpp     Device creation and interface dispatch
    ├── Shared/Shared.cpp         Shared helpers
    ├── Validation/ImplVal.cpp    Validation layer
    ├── VK/ImplVK.cpp             Vulkan backend
    ├── D3D12/ImplD3D12.cpp       D3D12 backend
    ├── D3D11/ImplD3D11.cpp       D3D11 backend
    ├── Metal/ImplMetal.cpp       Metal backend
    ├── WGPU/ImplWGPU.cpp         WebGPU backend
    └── NONE/ImplNONE.cpp         Do-nothing backend
```

NRI is **source-based**: you compile the backends you want into your program. There is no
`libNRI.so` to link. See [Getting started](01-getting-started.md#which-sources-to-compile) for
which files Prime-Engine compiles today.

---

## Terminology

NRI deliberately uses D3D12/Vulkan vocabulary. If a term is unfamiliar:

| Term | Meaning |
|---|---|
| **Entity** | An opaque object with a handle: `Device`, `Buffer`, `Texture`, `Pipeline`, ... |
| **Interface** | A struct full of function pointers, obtained once via `nriGetInterface` |
| **Descriptor** | A handle or pointer to a resource, used for shader binding |
| **Descriptor set** | A contiguous group of descriptors bound together |
| **Pipeline layout** | The declaration of what a pipeline expects: descriptor sets, root constants |
| **Root constant / root descriptor** | Data passed directly with a command, not via a descriptor heap (D3D12 "root signature" concept) |
| **Barrier** | An explicit ordering point between two access patterns on a resource |
| **Command buffer** | A recorded list of commands, submitted later (D3D12 "command list") |
| **Queue** | A hardware submission channel: graphics, compute or copy |
| **Fence** | A GPU-timeline counter the host can wait on |

---

## Related

- NVIDIA's repository: <https://github.com/NVIDIA-RTX/NRI>
- NRI's own README at `third_party/NRI/README.md` — the authoritative feature list
- Vulkan specification: <https://registry.khronos.org/vulkan/specs/latest/html/vkspec.html>
- D3D12 specification: <https://microsoft.github.io/DirectX-Specs/>
- Vulkan best practices: <https://developer.nvidia.com/blog/vulkan-dos-donts/>
