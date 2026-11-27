# Quick reference

Cheat sheets. Everything here is verified against `third_party/NRI/Include` at **NRI v192**
(12 November 2026).

---

## Entities

| Entity | Created by | Destroyed by |
|---|---|---|
| `Device` | `nriCreateDevice` | `nriDestroyDevice` |
| `Queue` | `CoreInterface::GetQueue` | with the device |
| `CommandAllocator` | `CreateCommandAllocator` | `DestroyCommandAllocator` |
| `CommandBuffer` | `CreateCommandBuffer` | `DestroyCommandBuffer` |
| `Fence` | `CreateFence` | `DestroyFence` |
| `Memory` | `AllocateMemory` | `FreeMemory` |
| `Buffer` | `CreateBuffer` / `CreateCommittedBuffer` / `CreatePlacedBuffer` | `DestroyBuffer` |
| `Texture` | `CreateTexture` / `CreateCommittedTexture` / `CreatePlacedTexture` | `DestroyTexture` |
| `Descriptor` | `CreateBufferView` / `CreateTextureView` / `CreateSampler` | `DestroyDescriptor` |
| `DescriptorPool` | `CreateDescriptorPool` | `DestroyDescriptorPool` |
| `DescriptorSet` | `AllocateDescriptorSets` | `ResetDescriptorPool` |
| `PipelineLayout` | `CreatePipelineLayout` | `DestroyPipelineLayout` |
| `Pipeline` | `CreateGraphicsPipeline` / `CreateComputePipeline` | `DestroyPipeline` |
| `PipelineCache` | `CreatePipelineCache` | `DestroyPipelineCache` |
| `QueryPool` | `CreateQueryPool` | `DestroyQueryPool` |
| `SwapChain` | `SwapChainInterface::CreateSwapChain` | `DestroySwapChain` |

---

## Enums

### `GraphicsAPI` (bit mask)

| Value | Bit |
|---|---|
| `ALL` | 0 (lazy default) |
| `NONE` | 1 << 0 |
| `D3D11` | 1 << 1 |
| `D3D12` | 1 << 2 |
| `VK` | 1 << 3 |
| `WGPU` | 1 << 4 |
| `METAL` | 1 << 5 |

### `Result`

| Value | # | Meaning |
|---|---|---|
| `EXT_ERROR` | −5 | 3rd-party SDK failure |
| `NOT_READY` | −4 | Retry (window resizing) |
| `DEVICE_LOST` | −3 | Recreate device |
| `OUT_OF_DATE` | −2 | Recreate swapchain / drop cache |
| `INVALID_SDK` | −1 | Runtime mismatch |
| `SUCCESS` | 0 | — |
| `FAILURE` | 1 | Bug |
| `INVALID_ARGUMENT` | 2 | Bug |
| `OUT_OF_MEMORY` | 3 | Too much, or array too small |

### `QueueType`

`GRAPHICS`, `COMPUTE`, `COPY`, `VIDEO_DECODE`, `VIDEO_ENCODE`

### `MemoryLocation`

`DEVICE`, `DEVICE_UPLOAD`, `HOST_UPLOAD`, `HOST_READBACK`

### `TextureType`

`TEXTURE_1D`, `TEXTURE_2D`, `TEXTURE_3D`

### `SharingMode`

`CONCURRENT` (default), `EXCLUSIVE`, `SIMULTANEOUS`

### `LoadOp` / `StoreOp`

`LoadOp`: `LOAD`, `CLEAR`
`StoreOp`: `STORE`, `DISCARD`, `NONE`

### `BindPoint`

`INHERIT`, `GRAPHICS`, `COMPUTE`, `RAY_TRACING`

### `Topology`

`POINT_LIST`, `LINE_LIST`, `LINE_STRIP`, `TRIANGLE_LIST`, `TRIANGLE_STRIP`, `LINE_LIST_WITH_ADJACENCY`, ...

### `CullMode` / `FillMode`

`CullMode`: `NONE`, `FRONT`, `BACK`
`FillMode`: `SOLID`, `WIREFRAME`

### `CompareOp`

`NONE`, `ALWAYS`, `NEVER`, `EQUAL`, `NOT_EQUAL`, `LESS`, `LESS_EQUAL`, `GREATER`, `GREATER_EQUAL`

### `IndexType`

`UINT16`, `UINT32`

### `SwapChainFormat`

`BT709_G10_16BIT`, `BT709_G22_8BIT`, `BT709_G22_10BIT`, `BT2020_G2084_10BIT`

---

## Usage bits

### `BufferUsageBits`

| Bit | Use |
|---|---|
| `SHADER_RESOURCE` | read-only SRV |
| `SHADER_RESOURCE_STORAGE` | read/write UAV |
| `VERTEX` | vertex buffer |
| `INDEX` | index buffer |
| `CONSTANT` | constant buffer |
| `ARGUMENT` | indirect args |
| `SCRATCH` | ray-tracing scratch |
| `SHADER_BINDING_TABLE` | ray-tracing SBT |

### `TextureUsageBits`

| Bit | Use |
|---|---|
| `SHADER_RESOURCE` | read-only SRV |
| `SHADER_RESOURCE_STORAGE` | read/write UAV |
| `COLOR_ATTACHMENT` | render target |
| `DEPTH_STENCIL_ATTACHMENT` | depth target |
| `SHADING_RATE_ATTACHMENT` | VRS source |
| `INPUT_ATTACHMENT` | subpass input |
| `HOST_TRANSFER` | synchronous host copy |

---

## Access and stage bits

### `AccessBits`

| Bit | Compatible stages |
|---|---|
| `NONE` | — |
| `INDEX_BUFFER` | `INDEX_INPUT` |
| `VERTEX_BUFFER` | `VERTEX_SHADER` |
| `CONSTANT_BUFFER` | `ALL_SHADERS` |
| `ARGUMENT_BUFFER` | `INDIRECT` |
| `COLOR_ATTACHMENT_READ` | `COLOR_ATTACHMENT` |
| `COLOR_ATTACHMENT_WRITE` | `COLOR_ATTACHMENT` |
| `DEPTH_STENCIL_ATTACHMENT_READ` | `DEPTH_STENCIL_ATTACHMENT` |
| `DEPTH_STENCIL_ATTACHMENT_WRITE` | `DEPTH_STENCIL_ATTACHMENT` |
| `SHADER_RESOURCE` | `ALL_SHADERS` |
| `SHADER_RESOURCE_STORAGE` | `ALL_SHADERS`, `CLEAR_STORAGE` |
| `COPY_SOURCE` | `COPY` |
| `COPY_DESTINATION` | `COPY` |

### `StageBits`

| Bit | Stage |
|---|---|
| `ALL` (0) | lazy default |
| `NONE` (0x7FFFFFFF) | no stage |
| `INDEX_INPUT` | index fetch |
| `VERTEX_SHADER` | VS |
| `TESS_CONTROL_SHADER` | HS |
| `TESS_EVALUATION_SHADER` | DS |
| `GEOMETRY_SHADER` | GS |
| `TASK_SHADER` | AS |
| `MESH_SHADER` | MS |
| `FRAGMENT_SHADER` | PS |
| `DEPTH_STENCIL_ATTACHMENT` | depth R/W |
| `COLOR_ATTACHMENT` | colour R/W |
| `COMPUTE_SHADER` | CS |
| `RAYGEN_SHADER` | ray gen |
| `COPY` | copies |
| `CLEAR_STORAGE` | storage clear |

### `Layout`

`UNDEFINED`, `GENERAL`, `PRESENT`, `COLOR_ATTACHMENT`, `DEPTH_STENCIL_ATTACHMENT`,
`DEPTH_READONLY_STENCIL_ATTACHMENT`, `DEPTH_ATTACHMENT_STENCIL_READONLY`, `DEPTH_STENCIL_READONLY`,
`SHADING_RATE_ATTACHMENT`, `INPUT_ATTACHMENT`, `SHADER_RESOURCE`, `SHADER_RESOURCE_STORAGE`,
`COPY_SOURCE`, `COPY_DESTINATION`

---

## Descriptor types

| Type | HLSL register | Resource |
|---|---|---|
| `SAMPLER` | `s` | sampler |
| `MUTABLE` | — | any non-sampler (pool only) |
| `TEXTURE` | `t` | texture SRV |
| `STORAGE_TEXTURE` | `u` | texture UAV |
| `INPUT_ATTACHMENT` | — | subpass input |
| `BUFFER` | `t` | typed buffer SRV |
| `STORAGE_BUFFER` | `u` | typed buffer UAV |
| `CONSTANT_BUFFER` | `b` | constant buffer |
| `STRUCTURED_BUFFER` | `t` | structured SRV |
| `STORAGE_STRUCTURED_BUFFER` | `u` | structured UAV |

---

## `BufferView`

| Value | HLSL |
|---|---|
| `BUFFER` | `Buffer` |
| `STRUCTURED_BUFFER` | `StructuredBuffer` |
| `BYTE_ADDRESS_BUFFER` | `ByteAddressBuffer` |
| `STORAGE_BUFFER` | `RWBuffer` |
| `STORAGE_STRUCTURED_BUFFER` | `RWStructuredBuffer` |
| `STORAGE_BYTE_ADDRESS_BUFFER` | `RWByteAddressBuffer` |
| `CONSTANT_BUFFER` | `ConstantBuffer` |

## `TextureView`

| Value | HLSL |
|---|---|
| `TEXTURE` | `Texture[1D/2D/3D](MS)` |
| `TEXTURE_ARRAY` | `Texture[1D/2D](MS)Array` |
| `TEXTURE_CUBE` | `TextureCube` |
| `TEXTURE_CUBE_ARRAY` | `TextureCubeArray` |
| `STORAGE_TEXTURE` | `RWTexture[1D/2D/3D](MS)` |
| `STORAGE_TEXTURE_ARRAY` | `RWTexture[1D/2D](MS)Array` |
| `SUBPASS_INPUT` | `SubpassInput` |
| `COLOR_ATTACHMENT` | (host only) |
| `DEPTH_STENCIL_ATTACHMENT` | (host only) |
| `SHADING_RATE_ATTACHMENT` | (host only) |

---

## CoreInterface — by group

### Query

`GetDeviceDesc`, `GetBufferDesc`, `GetTextureDesc`, `GetFormatSupport`, `GetQueue`

### Create

`CreateCommandAllocator`, `CreateCommandBuffer`, `CreateFence`, `CreateDescriptorPool`,
`CreatePipelineLayout`, `CreateGraphicsPipeline`, `CreateComputePipeline`, `CreatePipelineCache`,
`CreateQueryPool`, `CreateSampler`, `CreateBufferView`, `CreateTextureView`

### Destroy

`DestroyCommandAllocator`, `DestroyCommandBuffer`, `DestroyDescriptorPool`, `DestroyBuffer`,
`DestroyTexture`, `DestroyDescriptor`, `DestroyPipelineLayout`, `DestroyPipeline`,
`DestroyPipelineCache`, `DestroyQueryPool`, `DestroyFence`

### Memory

`AllocateMemory`, `FreeMemory`, `GetBufferMemoryDesc`, `GetTextureMemoryDesc`,
`BindBufferMemory`, `BindTextureMemory`

### Resources

`CreateBuffer`, `CreateTexture`, `CreateCommittedBuffer`, `CreateCommittedTexture`,
`CreatePlacedBuffer`, `CreatePlacedTexture`

### Descriptors

`AllocateDescriptorSets`, `UpdateDescriptorRanges`, `CopyDescriptorRanges`,
`ResetDescriptorPool`, `GetDescriptorSetOffsets`

### Command recording

`BeginCommandBuffer`, `EndCommandBuffer`, `ResetCommandAllocator`,
`CmdSetDescriptorPool`, `CmdSetPipelineLayout`, `CmdSetDescriptorSet`,
`CmdSetRootConstants`, `CmdSetRootDescriptor`, `CmdSetPipeline`

### Command state

`CmdSetIndexBuffer`, `CmdSetVertexBuffers`, `CmdSetViewports`, `CmdSetScissors`,
`CmdSetStencilReference`, `CmdSetDepthBounds`, `CmdSetBlendConstants`,
`CmdSetSampleLocations`, `CmdSetShadingRate`, `CmdSetDepthBias`

### Command rendering

`CmdBarrier`, `CmdBeginRendering`, `CmdEndRendering`, `CmdClearAttachments`

### Command drawing

`CmdDraw`, `CmdDrawIndexed`, `CmdDrawIndirect`, `CmdDrawIndexedIndirect`,
`CmdDispatch`, `CmdDispatchIndirect`

### Command transfer

`CmdCopyBuffer`, `CmdCopyTexture`, `CmdUploadBufferToTexture`, `CmdReadbackTextureToBuffer`,
`CmdZeroBuffer`, `CmdResolveTexture`, `CmdClearStorage`

### Queries

`CmdResetQueries`, `CmdBeginQuery`, `CmdEndQuery`, `CmdCopyQueries`,
`ResetQueries`, `GetQuerySize`, `GetCalibratedTimestamps`

### Submission

`QueueSubmit`, `QueueWaitIdle`, `DeviceWaitIdle`, `Wait`, `GetFenceValue`

### Host transfer

`MapBuffer`, `UnmapBuffer`, `UploadHostMemoryToTexture`, `ReadbackTextureToHostMemory`

### Misc

`GetBufferDeviceAddress`, `GetPipelineCacheData`, `SetDebugName`
`GetDeviceNativeObject`, `GetQueueNativeObject`, `GetCommandBufferNativeObject`,
`GetBufferNativeObject`, `GetTextureNativeObject`, `GetDescriptorNativeObject`
`GetBufferSharedHandle`, `GetTextureSharedHandle`, `GetFenceSharedHandle`, `DestroySharedHandle`

### Annotations

`QueueBeginAnnotation`, `QueueEndAnnotation`, `QueueAnnotation`,
`CmdBeginAnnotation`, `CmdEndAnnotation`, `CmdAnnotation`

---

## Key structs at a glance

### `DeviceCreationDesc`

```cpp
GraphicsAPI graphicsAPI;              // required
const AdapterDesc* adapterDesc;       // nullptr = probe
const QueueFamilyDesc* queueFamilies;
uint32_t queueFamilyNum;
bool enableNRIValidation;             // false by default
bool enableGraphicsAPIValidation;
bool enableMemoryZeroInitialization;
VKBindingOffsets vkBindingOffsets;
VKExtensions vkExtensions;
CallbackInterface callbackInterface;
AllocationCallbacks allocationCallbacks;
```

### `QueueFamilyDesc`

```cpp
const float* queuePriorities;    // [-1; 1]
uint32_t queueNum;
QueueType queueType;
```

### `AdapterDesc`

```cpp
char name[256];
Uid_t uid;
uint64_t videoMemorySize;
uint64_t sharedSystemMemorySize;
uint32_t deviceId;
uint32_t driverVersion;
uint32_t queueNum[QueueType::MAX_NUM];
Vendor vendor;
Architecture architecture;
GraphicsAPI supportedGraphicsAPIs;
```

### `BufferDesc`

```cpp
uint64_t size;
uint32_t structureStride;
BufferUsageBits usage;
bool byteAddress;
bool shared;
```

### `TextureDesc`

```cpp
TextureType type;
TextureUsageBits usage;
Format format;
Dim_t width, height, depth;
Dim_t mipNum, layerNum;
Sample_t sampleNum;
SharingMode sharingMode;
ClearValue optimizedClearValue;
bool shared;
```

### `MemoryDesc`

```cpp
uint64_t size;
uint32_t alignment;
MemoryType type;
bool mustBeDedicated;
```

### `ShaderDesc`

```cpp
StageBits stage;
const void* bytecode;
uint64_t size;
const char* entryPointName;      // DXIL only
Dim_t threadGroupSizeX/Y/Z;      // Metal only
```

### `GraphicsPipelineDesc`

```cpp
const PipelineLayout* pipelineLayout;
const VertexInputDesc* vertexInput;
InputAssemblyDesc inputAssembly;
RasterizationDesc rasterization;
const MultisampleDesc* multisample;
OutputMergerDesc outputMerger;
const ShaderDesc* shaders;
uint32_t shaderNum;
GraphicsPipelineBits flags;
Robustness robustness;
const PipelineCache* cache;
```

### `RenderingDesc`

```cpp
const AttachmentDesc* colors;
uint32_t colorNum;
AttachmentDesc depth;
AttachmentDesc stencil;
const Descriptor* shadingRate;
uint32_t viewMask;
```

### `AttachmentDesc`

```cpp
Descriptor* descriptor;      // attachment VIEW
ClearValue clearValue;
LoadOp loadOp;
StoreOp storeOp;
ResolveOp resolveOp;
Descriptor* resolveDst;
```

### `QueueSubmitDesc`

```cpp
const FenceSubmitDesc* waitFences;
uint32_t waitFenceNum;
const CommandBuffer* const* commandBuffers;
uint32_t commandBufferNum;
const FenceSubmitDesc* signalFences;
uint32_t signalFenceNum;
const SwapChain* swapChain;      // required if Reflex is on
uint64_t presentId;
```

### `SwapChainDesc`

```cpp
Window window;
const Queue* queue;
Dim_t width, height;
uint8_t textureNum;
SwapChainFormat format;
SwapChainBits flags;
uint8_t queuedFrameNum;
Scaling scaling;
Gravity gravityX, gravityY;
const HdrMetadata* hdrMetadata;
```

---

## Macros

| Macro | Purpose |
|---|---|
| `NRI_INTERFACE(name)` | `#name, sizeof(name)` for `nriGetInterface` |
| `Nri(X)` | C++: `X`; C: `NriX` |
| `NriFunc(X)` | C++: `X`; C: `nriX` |
| `NriConstant(X)` | C++: `X`; C: `NRI_X` |
| `NriStruct(X)` | struct definition |
| `NriEnum(X, type, ...)` | `enum class` in C++, plain enum in C |
| `NriBits(X, type, ...)` | bit mask enum with operators in C++ |
| `NriPtr(X)` | `X*`, null allowed |
| `NriRef(X)` | `X&` (C++) / `X*` (C), must be valid |
| `NriOut` | output parameter |
| `NriOptional` | zero is a valid value |
| `NriDefault(v)` | default argument |
| `NriDeref(p)` | portable "take address" |
| `NriZero` | `{}` (C++) / `{0}` (C) |
| `NriBgra(r,g,b)` | packed BGRA colour for annotations |
| `NRI_VERSION` | 192 |
| `NRI_VERSION_DATE` | "12 November 2026" |

---

## Constants

| Constant | Value | Meaning |
|---|---|---|
| `WHOLE_SIZE` | 0 | "to the end" for sizes |
| `REMAINING` | 0 | "all remaining" for mips/layers |
| `ALL` (sampleMask) | 0 | all samples |
| `BGRA_UNUSED` | 0 | no annotation colour |

---

## Extension interfaces

| Interface | Header | Key functions |
|---|---|---|
| `CoreInterface` | `NRI.h` | everything |
| `HelperInterface` | `Extensions/NRIHelper.h` | `CalculateAllocationNumber`, `AllocateAndBindMemory`, `UploadData`, `QueryVideoMemoryInfo` |
| `SwapChainInterface` | `Extensions/NRISwapChain.h` | `CreateSwapChain`, `AcquireNextTexture`, `QueuePresent`, `GetSwapChainTextures`, `WaitForPresent`, `GetDisplayDesc` |
| `StreamerInterface` | `Extensions/NRIStreamer.h` | `CreateStreamer`, `StreamBufferData`, `StreamConstantData`, `CmdCopyStreamedData`, `EndStreamerFrame` |
| `DescriptorHeapInterface` | `Extensions/NRIDescriptorHeap.h` | `CreateDescriptorHeap`, `WriteResourceDescriptors`, `CmdSetDescriptorHeap` |
| `RayTracingInterface` | `Extensions/NRIRayTracing.h` | `CreateAccelerationStructure`, `CmdBuildBottomLevel...`, `CmdBuildTopLevel...`, `CmdDispatchRays` |
| `MeshShaderInterface` | `Extensions/NRIMeshShader.h` | `CmdDrawMeshTasks`, `CmdDrawMeshTasksIndirect` |
| `LowLatencyInterface` | `Extensions/NRILowLatency.h` | `SetLatencySleepMode`, `LatencySleep`, `SetLatencyMarker`, `GetLatencyReport` |
| `UpscalerInterface` | `Extensions/NRIUpscaler.h` | `IsUpscalerSupported`, `CreateUpscaler`, `CmdDispatchUpscale` |
| `ImguiInterface` | `Extensions/NRIImgui.h` | `CreateImgui`, `CmdCopyImguiData`, `CmdDrawImgui` |
| `VideoInterface` | `Extensions/NRIVideo.h` | `CreateVideoSession`, `CmdDecodeVideo`, `CmdEncodeVideo` |
| `WrapperVK/D3D12/D3D11/MetalInterface` | `Extensions/NRIWrapper*.h` | native object access |

---

## Build defines

| Define | Effect |
|---|---|
| `NRI_ENABLE_VK_SUPPORT` | Vulkan backend |
| `NRI_ENABLE_D3D12_SUPPORT` | D3D12 backend |
| `NRI_ENABLE_D3D11_SUPPORT` | D3D11 backend |
| `NRI_ENABLE_METAL_SUPPORT` | Metal backend |
| `NRI_ENABLE_WGPU_SUPPORT` | WebGPU backend |
| `NRI_ENABLE_NONE_SUPPORT` | dummy backend |
| `NRI_ENABLE_VALIDATION_SUPPORT` | validation layer |
| `NRI_ENABLE_XLIB_SUPPORT` | X11 windows |
| `NRI_ENABLE_WAYLAND_SUPPORT` | Wayland windows |
| `NRI_ENABLE_DEBUG_NAMES_AND_ANNOTATIONS` | `SetDebugName`, NVTX/PIX |
| `NRI_ENABLE_IMGUI_EXTENSION` | ImGui renderer |
| `NRI_ENABLE_NVTX_SUPPORT` | NVTX annotations |
| `NRI_FORCE_C` | force C names from C++ |

---

## The five-line summary

```cpp
// 1. Device
AdapterDesc adapter = {}; uint32_t n = 1;
nriEnumerateAdapters(&adapter, n, GraphicsAPI::VK);
DeviceCreationDesc desc = { .graphicsAPI = GraphicsAPI::VK,
                            .adapterDesc = &adapter,
                            .enableNRIValidation = true };
Device* device = nullptr; nriCreateDevice(desc, device);
CoreInterface core = {}; nriGetInterface(*device, NRI_INTERFACE(CoreInterface), &core);

// 2. Frame
uint32_t idx; swap->AcquireNextTexture(*swap, *acquireSem, idx);
core.BeginCommandBuffer(*cmd, nullptr);
core.CmdBarrier(*cmd, barriers);                    // texture -> COLOR_ATTACHMENT
core.CmdBeginRendering(*cmd, rendering);            // attachment(s)
core.CmdSetPipelineLayout(*cmd, BindPoint::GRAPHICS, *layout);
core.CmdSetPipeline(*cmd, *pipeline);
core.CmdSetViewports(*cmd, &viewport, 1);           // NOT implicit
core.CmdSetScissors(*cmd, &scissor, 1);             // NOT implicit
core.CmdSetVertexBuffers(*cmd, 0, &vb, 1);
core.CmdSetIndexBuffer(*cmd, *ib, 0, IndexType::UINT32);
core.CmdDrawIndexed(*cmd, draw);
core.CmdEndRendering(*cmd);
core.CmdBarrier(*cmd, presentBarrier);              // texture -> PRESENT
core.EndCommandBuffer(*cmd);
core.QueueSubmit(*queue, submit);
swap->QueuePresent(*swap, *releaseSem, presentId);

// 3. Shutdown
core.DeviceWaitIdle(*device);
swap->DestroySwapChain(swap);
nriDestroyDevice(device);
```

---

Back to the [index](index.md).
