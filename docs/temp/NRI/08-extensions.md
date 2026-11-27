# Extensions

NRI's core interface covers rendering. Everything beyond that lives in **extensions** — separate
headers you include and interfaces you request only if you need them. If you do not compile an
extension in, requesting its interface returns `FAILURE` and costs you nothing.

---

## How extensions work

Same mechanism as the core interface:

```cpp
#include <Extensions/NRIHelper.h>

HelperInterface helper = {};
Result result = nriGetInterface(*device, NRI_INTERFACE(HelperInterface), &helper);
if (result != Result::SUCCESS) {
    // Not compiled in, or the backend does not support it.
}
```

Each extension is a `.h` in `Include/Extensions/`. Some need a matching CMake option
(`NRI_ENABLE_*`); others are always present.

---

## 1. HelperInterface — `Extensions/NRIHelper.h`

The one you will use first. It turns multi-step operations into single calls.

| Function | What it does |
|---|---|
| `CalculateAllocationNumber(device, resourceGroupDesc)` | How many `Memory` blocks you need for a group of resources |
| `AllocateAndBindMemory(device, resourceGroupDesc, allocations)` | Does the whole level-3 memory dance in one call |
| `UploadData(queue, textureUploadDescs, ..., bufferUploadDescs, ...)` | Creates staging buffers, records copies, submits, waits |
| `QueryVideoMemoryInfo(device, memoryLocation, out)` | How much VRAM is free/used |

Also a static inline helper in the same header:

```cpp
Format GetSupportedDepthFormat(const CoreInterface& core, const Device& device,
                               uint32_t minBits, bool stencil);
```

**Use it for every depth buffer.** Hardcoding `D32_SFLOAT` works on most desktop drivers and fails
on some — the helper queries `GetFormatSupport` and picks something that actually exists.

`UploadData` is the asset-loading path: one call instead of staging buffer + barrier + copy +
fence + wait.

---

## 2. SwapChainInterface — `Extensions/NRISwapChain.h`

Covered in full in [Swapchain and presentation](07-swapchain-and-present.md). Summary:

| Function | Purpose |
|---|---|
| `CreateSwapChain(device, desc, out)` | Create |
| `DestroySwapChain(swapChain)` | Destroy |
| `GetSwapChainTextures(swapChain, out textureNum)` | The presentable images |
| `AcquireNextTexture(swapChain, acquireSemaphore, out textureIndex)` | Get the next image |
| `QueuePresent(swapChain, releaseSemaphore, presentId)` | Show it |
| `WaitForPresent(swapChain, presentId)` | Block until displayed |
| `GetDisplayDesc(swapChain, out)` | Colour primaries, luminance, HDR flag |

Requires `NRI_ENABLE_XLIB_SUPPORT` and/or `NRI_ENABLE_WAYLAND_SUPPORT` on Linux.

---

## 3. StreamerInterface — `Extensions/NRIStreamer.h`

For per-frame data that changes constantly. Instead of creating a buffer per frame, the streamer
hands out slices of a big ring buffer.

| Function | Purpose |
|---|---|
| `CreateStreamer(device, desc, out)` | Create |
| `DestroyStreamer(streamer)` | Destroy |
| `StreamBufferData(...)` | Reserve space for buffer data |
| `StreamTextureData(...)` | Reserve space for texture data |
| `StreamConstantData(...)` | Reserve space for constants |
| `StreamHostData(...)` | Reserve space for arbitrary host bytes |
| `GetStreamerConstantBuffer(...)` | The constant buffer the streamer manages |
| `CmdCopyStreamedData(cmdBuffer, streamer)` | Record the copies |
| `BeginStreamerCopyBatch(streamer)` / `EndStreamerFrame(streamer)` | Frame bracketing |

**When to use it:** any data you write every frame — per-frame constants, dynamic vertex data,
particles, light lists. It removes the "one buffer per frame per object" explosion.

**When not to use it:** static assets. Use `HelperInterface::UploadData` for those.

---

## 4. DescriptorHeapInterface — `Extensions/NRIDescriptorHeap.h`

The modern alternative to descriptor sets. Instead of allocating sets from a pool, you build one big
heap and index into it directly from the shader.

| Function | Purpose |
|---|---|
| `CreateDescriptorHeap(device, desc, out)` | Create |
| `DestroyDescriptorHeap(heap)` | Destroy |
| `WriteResourceDescriptors(heap, ...)` | Fill resource slots |
| `WriteSamplerDescriptors(heap, ...)` | Fill sampler slots |
| `CmdSetDescriptorHeap(cmdBuffer, heap)` | Bind the heap |

This is what enables `RESOURCE_HEAP_DIRECTLY_INDEXED` and `SAMPLER_HEAP_DIRECTLY_INDEXED` pipeline
layout flags — a shader indexes the heap with a runtime number, which is how bindless rendering
works.

**Use it when** you have many materials/textures and want to avoid rebinding per draw. **Skip it
when** you are starting out; descriptor sets are simpler and perfectly adequate.

---

## 5. RayTracingInterface — `Extensions/NRIRayTracing.h`

The largest extension (22 KB header). Requires `features.rayTracing`.

### Acceleration structures

| Function | Purpose |
|---|---|
| `CreateAccelerationStructure(device, desc, out)` | Create (no memory) |
| `CreateCommittedAccelerationStructure(...)` | Create with memory |
| `CreatePlacedAccelerationStructure(...)` | Create with a `Memory` you own |
| `DestroyAccelerationStructure(as)` | Destroy |
| `GetAccelerationStructureMemoryDesc(...)` | Memory requirements |
| `BindAccelerationStructureMemory(...)` | Bind |
| `GetAccelerationStructureBuffer(as)` | The underlying buffer (for barriers) |
| `GetAccelerationStructureBuildScratchBufferSize(...)` | How much scratch you need |
| `GetAccelerationStructureUpdateScratchBufferSize(...)` | Scratch for refit |
| `GetAccelerationStructureHandle(as)` | For shaders |

### Building

| Function | Purpose |
|---|---|
| `CmdBuildBottomLevelAccelerationStructures(...)` | BLAS — per-mesh geometry |
| `CmdBuildTopLevelAccelerationStructures(...)` | TLAS — instance list |
| `CmdWriteAccelerationStructureSizes(...)` | Write sizes for indirect builds |
| `CmdCopyAccelerationStructure(...)` | Copy/compact |

### Micromaps

Displacement-micromap support: `CreateMicromap`, `CmdBuildMicromaps`, `CmdCopyMicromap`,
`CmdWriteMicromapSizes`, `GetMicromapBuffer`. Optional; only for alpha-tested/displaced geometry.

### Tracing

| Function | Purpose |
|---|---|
| `CreateRayTracingPipeline(device, desc, out)` | Pipeline with ray-tracing shaders |
| `WriteShaderGroupIdentifiers(...)` | Fill the shader binding table |
| `CmdDispatchRays(cmdBuffer, dispatchDesc)` | Trace |
| `CmdDispatchRaysIndirect(...)` | Trace, count from GPU |

### The shape of a ray-traced frame

```
1. Build BLAS per mesh (once, at load)
2. Build TLAS per frame (instances move)
3. Create the ray-tracing pipeline (once)
4. Write the shader binding table (once, or on change)
5. CmdDispatchRays into a storage texture
6. Barrier the texture to SHADER_RESOURCE
7. Composite it in a full-screen pass
```

That is the pattern every ray-traced renderer uses — NRI just gives you the primitives.

---

## 6. MeshShaderInterface — `Extensions/NRIMeshShader.h`

Small — two functions:

| Function | Purpose |
|---|---|
| `CmdDrawMeshTasks(cmdBuffer, x, y, z)` | Launch mesh shader workgroups |
| `CmdDrawMeshTasksIndirect(cmdBuffer, buffer, offset, count, stride)` | Same, count from GPU |

Requires `tiers.meshShader`. Mesh shaders replace the vertex+geometry pipeline with a compute-like
model: you generate geometry explicitly rather than feeding vertex buffers.

**Relevance to Prime-Engine:** this is the natural target for VirtualMeshStreaming. A mesh shader
can generate geometry from a compact cluster representation, which is exactly what GPU-driven
streaming needs.

---

## 7. LowLatencyInterface — `Extensions/NRILowLatency.h`

NVIDIA Reflex support.

| Function | Purpose |
|---|---|
| `SetLatencySleepMode(swapChain, mode, ...)` | Enable/configure Reflex |
| `LatencySleep(swapChain, value)` | Sleep before submit |
| `SetLatencyMarker(swapChain, marker, frameId)` | Tell the driver where you are in the frame |
| `GetLatencyReport(swapChain, out)` | Measured latency |

Requires an NVIDIA GPU and the driver to support Reflex. If `QueueSubmitDesc::swapChain` is not set,
Reflex cannot work — the header notes it is "Required if NRILowLatency is enabled for the swap chain".

**Use it when** input latency matters (competitive games, VR). **Skip it** for tooling.

---

## 8. UpscalerInterface — `Extensions/NRIUpscaler.h`

DLSS / FSR / XeSS through one API.

| Function | Purpose |
|---|---|
| `IsUpscalerSupported(device, type)` | Can this device do it? |
| `GetUpscalerProps(upscaler, out)` | What resolutions/features |
| `CreateUpscaler(device, desc, out)` | Create |
| `DestroyUpscaler(upscaler)` | Destroy |
| `CmdDispatchUpscale(cmdBuffer, upscaler, ...)` | Run the upscale |

**Use it when** you render below native resolution and want quality back. The API hides which SDK is
behind it — you pick a type and NRI dispatches to the right one.

---

## 9. ImguiInterface — `Extensions/NRIImgui.h`

A ready-made ImGui renderer, with **no ImGui dependency** in NRI itself.

| Function | Purpose |
|---|---|
| `CreateImgui(device, ...)` | Create the renderer |
| `DestroyImgui(imgui)` | Destroy |
| `CmdCopyImguiData(cmdBuffer, imgui, ...)` | Upload draw data |
| `CmdDrawImgui(cmdBuffer, imgui, ...)` | Draw it |

**Relevance to Prime-Engine:** this is the cheapest path to a debug overlay — FPS, frame time, light
count, draw calls. Worth wiring up early, because reading values back beats guessing.

---

## 10. VideoInterface — `Extensions/NRIVideo.h`

Video decode and encode.

| Function | Purpose |
|---|---|
| `GetVideoCapabilities(...)` | What codecs the device supports |
| `CreateVideoSession(...)` / `DestroyVideoSession(...)` | Session |
| `CreateVideoSessionParameters(...)` | Codec parameters |
| `CreateVideoPicture(...)` / `DestroyVideoPicture(...)` | Decoded frames |
| `CmdDecodeVideo(cmdBuffer, ...)` | Decode |
| `CmdEncodeVideo(cmdBuffer, ...)` | Encode |
| `CmdResolveVideoEncodeFeedback(...)` | Read encode feedback |
| `GetVideoEncodeFeedback(...)` | Encode statistics |
| `ResetVideoSession(...)` | Reset |
| `WriteVideoAnnexBParameterSets(...)` / `WriteVideoAnnexBEndOfStream(...)` | Bitstream helpers |

Not relevant to Prime-Engine yet. Listed for completeness.

---

## 11. Wrapper interfaces — native escape hatches

| Interface | Header | Gives you |
|---|---|---|
| `WrapperVKInterface` | `Extensions/NRIWrapperVK.h` | The `VkDevice`, `VkQueue`, etc. |
| `WrapperD3D12Interface` | `Extensions/NRIWrapperD3D12.h` | `ID3D12Device`, etc. |
| `WrapperD3D11Interface` | `Extensions/NRIWrapperD3D11.h` | `ID3D11Device`, etc. |
| `WrapperMetalInterface` | `Extensions/NRIWrapperMetal.h` | Metal objects |

These exist so you can drop to the native API when NRI does not expose something. Use sparingly —
every wrapper call is code that no longer works on the other backends.

There are also per-object escape hatches on `CoreInterface`:

```cpp
GetDeviceNativeObject(device);
GetQueueNativeObject(queue);
GetCommandBufferNativeObject(cmdBuffer);
GetBufferNativeObject(buffer);
GetTextureNativeObject(texture);
GetDescriptorNativeObject(descriptor);
```

---

## 12. Which extensions Prime-Engine actually needs

| Extension | Priority | Why |
|---|---|---|
| `HelperInterface` | **now** | Depth format selection, asset uploads, memory batching |
| `SwapChainInterface` | **now** | Nothing appears without it |
| `StreamerInterface` | soon | Per-frame constants without per-frame buffers |
| `ImguiInterface` | soon | Debug overlay — read values back instead of guessing |
| `MeshShaderInterface` | later | VirtualMeshStreaming target |
| `DescriptorHeapInterface` | later | Bindless materials, once material count grows |
| `RayTracingInterface` | later | After the forward renderer works |
| `LowLatencyInterface` | optional | Only if latency becomes a concern |
| `UpscalerInterface` | optional | Only if rendering below native |
| `VideoInterface` | not yet | — |

The rule: **add an extension when you have a problem it solves**, not because it exists. Each one is
more surface area to keep working across backends.

Next: [Pitfalls](09-pitfalls.md).
