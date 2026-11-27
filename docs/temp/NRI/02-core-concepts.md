# Core concepts

Before you meet buffers and pipelines, you need the five ideas that shape every NRI call. Getting
these right makes the rest of the API predictable; getting them wrong makes NRI feel arbitrary.

---

## 1. Entities are opaque handles

Everything NRI creates is a **forward-declared struct used only through a pointer**:

```cpp
NriForwardStruct(Device);
NriForwardStruct(Buffer);
NriForwardStruct(Texture);
NriForwardStruct(Pipeline);
NriForwardStruct(SwapChain);
NriForwardStruct(CommandBuffer);
```

You never dereference them, never `sizeof` them, never see their fields. `Device` is not a class
you can subclass — it is a tag whose real contents live inside the backend. That is deliberate: it
lets the Vulkan backend hold a `VkDevice` and the D3D12 backend hold an `ID3D12Device` behind the
same name, with zero cost.

The complete entity list:

| Entity | What it is |
|---|---|
| `Device` | A logical device — your handle to the GPU |
| `Queue` | A hardware submission channel (GRAPHICS / COMPUTE / COPY / VIDEO_*) |
| `CommandAllocator` | Memory that command buffers are allocated from |
| `CommandBuffer` | A recorded list of commands |
| `Fence` | A GPU timeline counter the host can wait on |
| `Memory` | A blob of GPU or host memory |
| `Buffer` | Linear data (vertices, indices, constants, storage) |
| `Texture` | Multidimensional data (images, render targets, depth) |
| `Descriptor` | A handle or pointer to a resource, for shader binding |
| `DescriptorSet` | A contiguous group of descriptors |
| `DescriptorPool` | The pool descriptor sets are allocated from |
| `PipelineLayout` | What a pipeline expects: descriptor sets, root constants |
| `Pipeline` | Compiled shaders + fixed-function state |
| `PipelineCache` | A blob of pre-compiled pipelines to speed up creation |
| `QueryPool` | A collection of queries (timestamps, occlusion, ...) |
| `SwapChain` | The array of presentable images |

---

## 2. Functionality comes from interfaces

There is no `nriCreateBuffer()` free function. Instead, `nriGetInterface` hands you a **struct full
of function pointers**:

```cpp
CoreInterface core = {};
nriGetInterface(*device, NRI_INTERFACE(CoreInterface), &core);

core.CreateBuffer(*device, bufferDesc, buffer);
```

`NRI_INTERFACE(CoreInterface)` expands to two things:

```cpp
#define NRI_INTERFACE(name) #name, sizeof(name)
```

So the call is really:

```cpp
nriGetInterface(*device, "CoreInterface", sizeof(CoreInterface), &core);
```

The string finds the interface; the **size** verifies your header matches the binary. If they
disagree you get `FAILURE`, not corrupted memory — that is the safety check that makes
header/library mismatches a clean error.

### Why interfaces instead of plain functions

Three reasons, all practical:

1. **No global state.** Two devices in one process each have their own `CoreInterface`.
2. **No linking problem.** There is no `libNRI.so`; the interface is filled in at device creation.
3. **Extensions are free.** An interface you did not compile in simply is not there.

### The interfaces

| Interface | Purpose |
|---|---|
| `CoreInterface` | Everything: create, destroy, record, submit |
| `HelperInterface` | Memory batching, uploads, format queries |
| `SwapChainInterface` | Presentation |
| `RayTracingInterface` | Acceleration structures, rays |
| `MeshShaderInterface` | Mesh / task shaders |
| `LowLatencyInterface` | NVIDIA Reflex |
| `StreamerInterface` | Per-frame data upload |
| `DescriptorHeapInterface` | Directly-indexed heaps |
| `ImguiInterface` | ImGui renderer |
| `UpscalerInterface` | DLSS / FSR / XeSS |
| `VideoInterface` | Video decode/encode |
| `WrapperD3D12Interface` etc. | Escape hatches to native objects |

---

## 3. Every call returns `Result`

Almost every NRI function returns `Result` instead of throwing or aborting:

```cpp
Result result = core.CreateBuffer(*device, bufferDesc, buffer);
if (result != Result::SUCCESS) { /* handle it */ }
```

`Result` is a single `int8_t` with a deliberate sign convention:

```
negative  = bad, but possibly recoverable
zero      = SUCCESS
positive  = bad, and probably fatal
```

| Value | # | Recovery strategy |
|---|---|---|
| `EXT_ERROR` | −5 | Report; a 3rd-party SDK failed |
| `NOT_READY` | −4 | **Retry** after pumping window events |
| `DEVICE_LOST` | −3 | Recreate the device |
| `OUT_OF_DATE` | −2 | Recreate the swapchain (or drop a stale pipeline cache) |
| `INVALID_SDK` | −1 | Install/fix the runtime |
| `SUCCESS` | 0 | — |
| `FAILURE` | 1 | Bug in your code |
| `INVALID_ARGUMENT` | 2 | Bug in your code |
| `OUT_OF_MEMORY` | 3 | Reduce usage, or grow the array |

The distinction matters because `NOT_READY` and `OUT_OF_DATE` are **normal** during window
resizing. A blanket `if (result != SUCCESS) abort();` turns a resize into a crash.

> **Tip:** `nriEnumerateAdapters` returns `OUT_OF_MEMORY` when your array is too small — and it
> writes the *real* count back into the `adapterDescNum` argument, so you can resize and retry
> rather than guessing.

---

## 4. `NriOptional` means "zero is a valid value"

NRI uses a macro instead of a separate "has-value" flag:

```cpp
#define NriOptional   // i.e. can be 0 (keep an eye on comments)
```

It expands to nothing. It exists purely as documentation: a field marked `NriOptional` may legally
be zero, and leaving it zero selects a default.

**Consequence:** you must zero-initialise every descriptor struct.

```cpp
BufferDesc desc = {};          // correct: all NriOptional fields are 0
BufferDesc desc;               // WRONG: garbage in NriOptional fields
```

The header says this outright: *"always zero initialize structs via `{}` if designated initializers
are not used (at least to honor `NriOptional`)"*.

The recommended style is designated initializers, which zero everything you do not name:

```cpp
BufferDesc desc = {
    .size  = vertexCount * sizeof(Vertex),
    .usage = BufferUsageBits::VERTEX,
};
```

### The pointer macros

| Macro | Expands to | Meaning |
|---|---|---|
| `NriPtr(X)` | `X*` | NULL is allowed |
| `NriRef(X)` | `X&` (C++) / `X*` (C) | Valid object required |
| `NriOut` | — | Output parameter, must be writable |
| `NriDeref(p)` | `&p` (C++) / `p` (C) | Portable "take address" |
| `NriDefault(v)` | `= v` (C++) / nothing (C) | Portable default argument |

Read `NriRef(Device)` in a signature as "you must pass a valid device". Read `NriPtr(Device)` as
"you may pass null".

---

## 5. C and C++ from one header

NRI is a single C-compatible header set. It compiles as C or C++ and adapts names accordingly.

In **C++** everything is in `namespace nri`:

```cpp
namespace nri {
    struct BufferDesc { ... };
    enum class GraphicsAPI : uint8_t { ... };
}
nri::BufferDesc desc = {};
```

In **C** everything is prefixed:

```c
NriBufferDesc desc = { 0 };   /* typedef struct NriBufferDesc NriBufferDesc */
```

You can force the C names from C++ by defining `NRI_FORCE_C` before including.

### Enums are scoped in C++, plain in C

```cpp
// C++
Nri(Format) f = Format::RGBA8_UNORM;
Nri(QueueType) q = QueueType::GRAPHICS;

// C
NriFormat f = NriFormat_RGBA8_UNORM;
NriQueueType q = NriQueueType_GRAPHICS;
```

Bit masks get operators in C++ so you can write `StageBits::VERTEX_SHADER | StageBits::FRAGMENT_SHADER`.
In C you use `|` on the plain integers, which works the same way.

---

## 6. The naming convention

NRI's macros make one API look natural in both languages:

| Macro | C++ | C |
|---|---|---|
| `Nri(Buffer)` | `Buffer` | `NriBuffer` |
| `NriFunc(GetSupportedDepthFormat)` | `GetSupportedDepthFormat` | `nriGetSupportedDepthFormat` |
| `NriConstant(ALL)` | `ALL` | `NRI_ALL` |
| `NriStruct(BufferDesc)` | `struct BufferDesc` | `typedef struct NriBufferDesc NriBufferDesc; struct NriBufferDesc` |
| `NriEnum(Format, uint8_t, ...)` | `enum class Format : uint8_t` | `typedef enum NriFormat_ {...} NriFormat_` |
| `NriBits(StageBits, uint32_t, ...)` | `enum class` + operators | `typedef uint32_t NriStageBits` + constants |

You write the short form in C++ and never think about it. The macros do the translation.

---

## 7. Threading

NRI is thread-safe where the header says so. The header annotates each interface:

```cpp
// Threadsafe: yes
NriStruct(CoreInterface) { ... };
```

Practical rules:

- **Creating and destroying objects** is thread-safe.
- **Recording a command buffer** is *not* — one thread per command buffer.
- **A queue** may be submitted to from multiple threads, but ordering is only guaranteed within
  one submission.
- **Descriptor updates** should be done before submission, not while the GPU is using the set.

---

## 8. The shape of a frame

Everything above converges into one pattern, repeated every frame:

```
  ┌─ startup ──────────────────────────────────────────────┐
  │  enumerate adapters → create device → get interfaces   │
  │  create queues, swapchain, pipelines, buffers, memory  │
  └────────────────────────────────────────────────────────┘

  ┌─ every frame ──────────────────────────────────────────┐
  │  AcquireNextTexture                                    │
  │  BeginCommandBuffer                                    │
  │    CmdBarrier (transition the texture to an attachment)│
  │    CmdBeginRendering / CmdSetPipeline / CmdDraw        │
  │    CmdEndRendering                                     │
  │    CmdBarrier (transition the texture to PRESENT)      │
  │  EndCommandBuffer                                      │
  │  QueueSubmit                                           │
  │  QueuePresent                                          │
  └────────────────────────────────────────────────────────┘

  ┌─ shutdown ─────────────────────────────────────────────┐
  │  destroy everything in reverse order → nriDestroyDevice│
  └────────────────────────────────────────────────────────┘
```

The middle block is where all the interesting work happens. The next pages fill it in:
[Resources and memory](03-resources-and-memory.md) →
[Pipelines and shaders](04-pipelines-and-shaders.md) →
[Command recording](05-command-recording.md) →
[Synchronization](06-synchronization.md) →
[Swapchain](07-swapchain-and-present.md).
