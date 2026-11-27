# Getting started

This page takes you from "NRI is a folder in `third_party`" to "a device exists and you can
submit a command buffer". By the end you will have enumerated adapters, created a device,
fetched the interfaces, and recorded your first commands.

---

## 1. Which sources to compile

NRI is **not a library you link** — it is a set of `.cpp` files you compile into your program.
The backends are selected at compile time, so an unused backend costs you nothing.

Prime-Engine compiles these today (see `docs/temp/NRI` and the PBS group `NRI`):

| Source | Needed? | Why |
|---|---|---|
| `Source/Creation/Creation.cpp` | **yes** | Device creation and interface dispatch — nothing works without it |
| `Source/Shared/Shared.cpp` | **yes** | Shared helpers used by every backend |
| `Source/Validation/ImplVal.cpp` | recommended | The NRI validation layer; catches your mistakes early |
| `Source/NONE/ImplNONE.cpp` | optional | A do-nothing backend, useful for headless tests |
| `Source/VK/ImplVK.cpp` | **on Linux** | The Vulkan backend |
| `Source/D3D12/ImplD3D12.cpp` | on Windows | D3D12 backend |
| `Source/D3D11/ImplD3D11.cpp` | on Windows | D3D11 backend |
| `Source/Metal/ImplMetal.cpp` | on macOS | Metal backend |
| `Source/WGPU/ImplWGPU.cpp` | rarely | WebGPU backend |

**Do not compile backends you cannot build.** `ImplVK.cpp` needs `vk_mem_alloc.h`; the D3D
backends need the Windows SDK; `ImplMetal.cpp` needs Apple's `Metal.hpp`. Each fails loudly
with a missing header if you get it wrong, which is a fast failure rather than a subtle one.

Include roots:

```
third_party/NRI/Include
third_party/NRI/Source
third_party/NRI/Source/Shared
```

Compile flags: **`-std=c++17`** (NRI's CMakeLists asks for `cxx_std_17`). If your project is on
a newer standard, pin NRI's files to C++17 — the rest of the engine can stay on whatever it uses.

Optional defines, matching the CMake options:

| Define | Effect |
|---|---|
| `NRI_ENABLE_VK_SUPPORT` | Compile in the Vulkan backend |
| `NRI_ENABLE_D3D12_SUPPORT` | Compile in the D3D12 backend |
| `NRI_ENABLE_D3D11_SUPPORT` | Compile in the D3D11 backend |
| `NRI_ENABLE_NONE_SUPPORT` | Compile in the dummy backend |
| `NRI_ENABLE_VALIDATION_SUPPORT` | Compile in the validation layer |
| `NRI_ENABLE_XLIB_SUPPORT` | X11 window support |
| `NRI_ENABLE_WAYLAND_SUPPORT` | Wayland window support |
| `NRI_ENABLE_DEBUG_NAMES_AND_ANNOTATIONS` | `SetDebugName`, NVTX/PIX annotations |

---

## 2. Include the headers

```cpp
#include <NRI.h>                            // core interface, entities, command buffer
#include <Extensions/NRIDeviceCreation.h>   // nriCreateDevice and friends
#include <Extensions/NRISwapChain.h>        // presentation
#include <Extensions/NRIHelper.h>           // optional helpers
```

In C++, everything lives in `namespace nri`. Functions keep their `nri` prefix:

```cpp
using namespace nri;   // convenient; or qualify everything as nri::nriCreateDevice
```

---

## 3. Enumerate adapters

Before you can create a device you need to know which GPU to use. `nriEnumerateAdapters` fills
an array of `AdapterDesc`:

```cpp
AdapterDesc adapterDescs[8] = {};
uint32_t adapterDescNum = 8;

Result result = nriEnumerateAdapters(adapterDescs, adapterDescNum, GraphicsAPI::VK);
if (result != Result::SUCCESS)
{
    // OUT_OF_MEMORY means "your array was too small" - it also writes the real count
    // back into adapterDescNum, so you can resize and retry.
}
```

`AdapterDesc` tells you what you need to pick a GPU:

```cpp
struct AdapterDesc
{
    char name[256];                              // "NVIDIA GeForce RTX 5080"
    Uid_t uid;                                   // LUID (preferred) or UUID
    uint64_t videoMemorySize;                    // dedicated VRAM, bytes
    uint64_t sharedSystemMemorySize;             // shared system memory, bytes
    uint32_t deviceId;
    uint32_t driverVersion;                      // meaning is API/OS dependent
    uint32_t queueNum[(uint32_t)QueueType::MAX_NUM];   // queues available per type
    Vendor vendor;                               // UNKNOWN / NVIDIA / AMD / INTEL
    Architecture architecture;                   // UNKNOWN / INTEGRATED / DISCRETE
    GraphicsAPI supportedGraphicsAPIs;           // a bit mask
};
```

### The adapter mask matters

Passing `GraphicsAPI::VK` is not just a filter — it is a **performance** decision. Without a
mask, `nriCreateDevice` probes *every* compiled backend, which on Windows means creating a DXGI
factory and D3D12 devices, and keeping `D3D12Core.dll` loaded, for a Vulkan app. Measured on an
RTX 3090 Ti, restricting the mask drops device creation from ~1.65 s to ~1.1 s.

So: **always pass the API you actually intend to use.**

`GraphicsAPI` is a bit mask:

```cpp
ALL     = 0          // lazy default: "any of them"
NONE    = 1 << 0     // supports everything, does nothing
D3D11   = 1 << 1
D3D12   = 1 << 2
VK      = 1 << 3
WGPU    = 1 << 4
METAL   = 1 << 5
```

---

## 4. Create a device

```cpp
DeviceCreationDesc desc = {};               // zero-init: NriOptional fields rely on it
desc.graphicsAPI = GraphicsAPI::VK;
desc.adapterDesc = &adapterDescs[0];        // nullptr = let NRI pick
desc.enableNRIValidation = true;            // do this while developing

Device* device = nullptr;
result = nriCreateDevice(desc, device);
```

### The fields you will actually touch

| Field | Default | When to change it |
|---|---|---|
| `graphicsAPI` | — | **Required.** Pick one API. |
| `adapterDesc` | `nullptr` | Pick a specific GPU. `nullptr` probes and picks. |
| `queueFamilies` / `queueFamilyNum` | one GRAPHICS queue | Add COMPUTE or COPY queues |
| `enableNRIValidation` | `false` | **Turn on while developing.** |
| `enableGraphicsAPIValidation` | `false` | Enables the GAPI's own validation layer |
| `enableMemoryZeroInitialization` | `false` | Page-clear allocations (VK does not clear by default) |
| `vkExtensions` | — | Vulkan: extra device extensions to enable |
| `vkBindingOffsets` | — | Vulkan: shifts binding indices per register space |
| `allocationCallbacks` | — | Custom allocator; NRI itself allocates very little |
| `callbackInterface` | — | Error and abort callbacks |

> **Note:** One `GRAPHICS` queue is created by default. If you only ever use one queue type,
> NRI can use `EXCLUSIVE` sharing internally and you never need ownership transfers. Adding a
> `COMPUTE` or `COPY` queue switches new resources to `CONCURRENT` sharing where needed.

### Adding queues

```cpp
QueueFamilyDesc queueFamilies[2] = {};
queueFamilies[0].queueNum = 1;
queueFamilies[0].queueType = QueueType::GRAPHICS;
queueFamilies[1].queueNum = 2;
queueFamilies[1].queueType = QueueType::COPY;

desc.queueFamilies = queueFamilies;
desc.queueFamilyNum = 2;
```

Put `GRAPHICS` first — the comment in the header says "put GRAPHICS queue at the beginning of
the list".

---

## 5. Fetch the interfaces

NRI hands out functionality through **interface structs** full of function pointers. There is no
`nriCreateBuffer()` free function; you call `coreInterface->CreateBuffer(...)`.

```cpp
CoreInterface coreInterface = {};
result = nriGetInterface(*device, NRI_INTERFACE(CoreInterface), &coreInterface);
```

`NRI_INTERFACE(name)` expands to `#name, sizeof(name)` — the string and the size. NRI uses both:
the name to find the interface, the size to verify your header matches the library.

The interfaces you will likely need:

| Interface | Header | Purpose |
|---|---|---|
| `CoreInterface` | `NRI.h` | Everything: create, destroy, record, submit |
| `HelperInterface` | `Extensions/NRIHelper.h` | Memory batching, upload helpers, format queries |
| `SwapChainInterface` | `Extensions/NRISwapChain.h` | Presentation |
| `RayTracingInterface` | `Extensions/NRIRayTracing.h` | Acceleration structures, dispatch rays |
| `MeshShaderInterface` | `Extensions/NRIMeshShader.h` | Mesh and task shaders |
| `LowLatencyInterface` | `Extensions/NRILowLatency.h` | NVIDIA Reflex |
| `StreamerInterface` | `Extensions/NRIStreamer.h` | Easy per-frame data upload |
| `DescriptorHeapInterface` | `Extensions/NRIDescriptorHeap.h` | Directly-indexed descriptor heaps |
| `ImguiInterface` | `Extensions/NRIImgui.h` | ImGui renderer (no ImGui dependency) |
| `UpscalerInterface` | `Extensions/NRIUpscaler.h` | DLSS / FSR / XeSS |
| `VideoInterface` | `Extensions/NRIVideo.h` | Video decode/encode |

> **Warning:** An interface is only present if the backend was compiled in. Asking for
> `SwapChainInterface` on a build without `NRI_ENABLE_VK_SUPPORT` (and so on) returns
> `FAILURE`, not a crash — check the result.

---

## 6. Check every result

`Result` is a small enum where **negative means "bad but possibly recoverable"** and
**positive means "bad and likely fatal"**:

| Value | Number | Meaning |
|---|---|---|
| `EXT_ERROR` | −5 | A 3rd-party SDK failed; details are reported |
| `NOT_READY` | −4 | VK: zero surface extent; WGPU: no texture yet. Pump events and retry |
| `DEVICE_LOST` | −3 | The GPU went away |
| `OUT_OF_DATE` | −2 | Swapchain needs recreation, or a pipeline cache is stale |
| `INVALID_SDK` | −1 | D3D12: interfaces missing / SDK mismatch |
| `SUCCESS` | 0 | — |
| `FAILURE` | 1 | Generic failure |
| `INVALID_ARGUMENT` | 2 | You passed something wrong |
| `OUT_OF_MEMORY` | 3 | Allocation failed (also: adapter array too small) |

```cpp
#define NRI_CHECK(call)                                                     \
    do {                                                                    \
        nri::Result _r = (call);                                            \
        if (_r != nri::Result::SUCCESS) {                                   \
            fprintf(stderr, "%s failed: %d\n", #call, (int)_r);             \
            abort();                                                        \
        }                                                                   \
    } while (false)
```

> **Note:** `NOT_READY` and `OUT_OF_DATE` are *normal* during window resizing, not bugs. Handle
> them by pumping events and retrying, not by aborting.

---

## 7. First commands

```cpp
// A command allocator comes from a queue.
CommandAllocator* cmdAllocator = nullptr;
NRI_CHECK(coreInterface->CreateCommandAllocator(*graphicsQueue, cmdAllocator));

// Command buffers come from an allocator.
CommandBuffer* cmdBuffer = nullptr;
NRI_CHECK(coreInterface->CreateCommandBuffer(*cmdAllocator, cmdBuffer));

// Record.
NRI_CHECK(coreInterface->BeginCommandBuffer(*cmdBuffer, nullptr));   // nullptr: no descriptor pool yet
// ... CmdSetPipeline, CmdBeginRendering, CmdDraw, ...
NRI_CHECK(coreInterface->EndCommandBuffer(*cmdBuffer));

// Submit.
Fence* fence = nullptr;
FenceDesc fenceDesc = {};
fenceDesc.initialValue = 0;
NRI_CHECK(coreInterface->CreateFence(*device, fenceDesc, fence));

FenceSubmitDesc signalFence = {};
signalFence.fence = fence;
signalFence.value = 1;
signalFence.stages = StageBits::ALL;

QueueSubmitDesc submitDesc = {};
submitDesc.commandBuffers = &cmdBuffer;
submitDesc.commandBufferNum = 1;
submitDesc.signalFences = &signalFence;
submitDesc.signalFenceNum = 1;

NRI_CHECK(coreInterface->QueueSubmit(*graphicsQueue, submitDesc));

// Wait on the host.
coreInterface->Wait(*fence, 1);
```

`BeginCommandBuffer` takes an optional `DescriptorPool`. Pass `nullptr` if you have not set one
up yet, or pass your pool to allow `CmdSetDescriptorSet` with an allocated set. See
[Pipelines and shaders](04-pipelines-and-shaders.md).

---

## 8. Clean up

Destruction is explicit and **order matters**: destroy children before parents.

```cpp
coreInterface->DestroyFence(fence);
coreInterface->DestroyCommandBuffer(cmdBuffer);
coreInterface->DestroyCommandAllocator(cmdAllocator);

nriDestroyDevice(device);
```

> **Warning:** Destroying a device with live objects underneath it is a bug. NRI's validation
> layer (`enableNRIValidation`) reports it. Call `nriReportLiveObjects(device)` before
> `nriDestroyDevice` while you are getting the lifetime right — it lists what you forgot.

---

## 9. A minimal full program

```cpp
#include <NRI.h>
#include <Extensions/NRIDeviceCreation.h>
#include <cstdio>

using namespace nri;

int main()
{
    AdapterDesc adapter = {};
    uint32_t adapterNum = 1;

    if (nriEnumerateAdapters(&adapter, adapterNum, GraphicsAPI::VK) != Result::SUCCESS)
        return 1;

    printf("Adapter: %s (%llu MiB VRAM)\n", adapter.name,
           (unsigned long long)(adapter.videoMemorySize >> 20));

    DeviceCreationDesc desc = {};
    desc.graphicsAPI = GraphicsAPI::VK;
    desc.adapterDesc = &adapter;
    desc.enableNRIValidation = true;

    Device* device = nullptr;
    if (nriCreateDevice(desc, device) != Result::SUCCESS)
        return 1;

    CoreInterface core = {};
    if (nriGetInterface(*device, NRI_INTERFACE(CoreInterface), &core) != Result::SUCCESS)
        return 1;

    printf("NRI version: %u\n", core.GetDeviceDesc(*device).nriVersion);

    nriDestroyDevice(device);
    return 0;
}
```

That is enough to prove the device works. Next: [Core concepts](02-core-concepts.md) explains
why the API is shaped this way before you meet resources and pipelines.
