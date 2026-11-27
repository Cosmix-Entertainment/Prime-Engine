# Resources and memory

NRI separates *creating a resource* from *giving it memory*. That is the Vulkan model, and it is
the single biggest thing that surprises people coming from D3D11 or OpenGL. This page explains why,
then shows the three levels at which you can handle it.

---

## 1. Buffers

A buffer is a linear array of bytes. You describe it with `BufferDesc`:

```cpp
NriStruct(BufferDesc) {
    uint64_t size;                // bytes
    uint32_t structureStride;     // enables STRUCTURED views; 0 = none
    Nri(BufferUsageBits) usage;
    bool byteAddress;             // enables BYTE_ADDRESS views
    NriOptional bool shared;      // for cross-process sharing (needs features.sharedResources)
};
```

### Usage bits — pick every use up front

```cpp
NriBits(BufferUsageBits, uint16_t,
    NONE                     = 0,
    SHADER_RESOURCE          = 1 << 0,   // read-only SRV
    SHADER_RESOURCE_STORAGE  = 1 << 1,   // read/write UAV
    VERTEX                   = 1 << 2,   // vertex buffer
    INDEX                    = 1 << 3,   // index buffer
    CONSTANT                 = 1 << 4,   // constant buffer (D3D11: can't combine with others)
    ARGUMENT                 = 1 << 5,   // indirect argument buffer
    SCRATCH                  = 1 << 6,   // ray-tracing scratch
    SHADER_BINDING_TABLE     = 1 << 7,   // ray-tracing SBT
    ...
);
```

> **Warning:** `usage` is fixed at creation. A buffer created without `VERTEX` cannot be used as a
> vertex buffer, ever. Decide all uses before you create it — you cannot add one later without
> recreating the resource.

A vertex buffer:

```cpp
BufferDesc desc = {
    .size  = vertexCount * sizeof(Vertex),
    .usage = BufferUsageBits::VERTEX,
};
Buffer* vertexBuffer = nullptr;
NRI_CHECK(core.CreateBuffer(*device, desc, vertexBuffer));
```

A constant buffer:

```cpp
BufferDesc desc = {
    .size  = sizeof(Constants),        // must satisfy alignment, see below
    .usage = BufferUsageBits::CONSTANT,
};
```

An index buffer with 32-bit indices:

```cpp
BufferDesc desc = {
    .size  = indexCount * sizeof(uint32_t),
    .usage = BufferUsageBits::INDEX,
};
```

---

## 2. Textures

A texture is multidimensional. `TextureDesc`:

```cpp
NriStruct(TextureDesc) {
    Nri(TextureType) type;              // TEXTURE_1D / TEXTURE_2D / TEXTURE_3D
    Nri(TextureUsageBits) usage;
    Nri(Format) format;
    Nri(Dim_t) width;
    NriOptional Nri(Dim_t) height;
    NriOptional Nri(Dim_t) depth;
    NriOptional Nri(Dim_t) mipNum;      // 0 -> 1 mip
    NriOptional Nri(Dim_t) layerNum;    // 0 -> 1 layer
    NriOptional Nri(Sample_t) sampleNum;// 0 -> 1 sample
    NriOptional Nri(SharingMode) sharingMode;
    NriOptional Nri(ClearValue) optimizedClearValue;
    NriOptional bool shared;
};
```

### Usage bits

```cpp
NriBits(TextureUsageBits, uint16_t,
    NONE                     = 0,
    SHADER_RESOURCE          = 1 << 0,   // read-only SRV
    SHADER_RESOURCE_STORAGE  = 1 << 1,   // read/write UAV
    COLOR_ATTACHMENT         = 1 << 2,   // render target
    DEPTH_STENCIL_ATTACHMENT = 1 << 3,   // depth-stencil target
    SHADING_RATE_ATTACHMENT  = 1 << 4,
    INPUT_ATTACHMENT         = 1 << 5,   // subpass input
    HOST_TRANSFER            = 1 << 6,   // synchronous host copy
    VIDEO_DECODE             = 1 << 7,
    VIDEO_ENCODE             = 1 << 8,
    ...
);
```

A render target you will also read in a shader needs **both** bits:

```cpp
TextureDesc desc = {
    .type   = TextureType::TEXTURE_2D,
    .usage  = TextureUsageBits::COLOR_ATTACHMENT | TextureUsageBits::SHADER_RESOURCE,
    .format = Format::RGBA8_UNORM,
    .width  = 1920,
    .height = 1080,
};
```

That is exactly the pattern a G-Buffer needs — every G-Buffer target is written as an attachment
and read by the lighting pass.

A depth buffer, with the format chosen by NRI's helper rather than hardcoded:

```cpp
// GetSupportedDepthFormat picks the best format the device supports.
Format depthFormat = GetSupportedDepthFormat(core, *device, 24, false);

TextureDesc desc = {
    .type   = TextureType::TEXTURE_2D,
    .usage  = TextureUsageBits::DEPTH_STENCIL_ATTACHMENT,
    .format = depthFormat,
    .width  = 1920,
    .height = 1080,
};
```

> **Tip:** Never hardcode a depth format. NRI's are `D16_UNORM`, `D24_UNORM_S8_UINT`,
> `D32_SFLOAT` and `D32_SFLOAT_S8_UINT` — note `D32_SFLOAT`, not `D32_FLOAT`. Not every driver
> supports every one; the helper queries `GetFormatSupport` and picks a working format.

---

## 3. Views — the resource/descriptor split

A `Texture` or `Buffer` is the *storage*. A **view** is how a shader sees it. You create views
separately:

```cpp
NriStruct(BufferViewDesc) {
    const NriPtr(Buffer) buffer;
    Nri(BufferView) type;
    uint64_t offset;
    uint64_t size;                  // WHOLE_SIZE is fine
    NriOptional Nri(Format) format; // needed for typed views
    NriOptional uint32_t structureStride; // needed for structured views
};
```

```cpp
NriEnum(BufferView, uint8_t,
    BUFFER,                          // HLSL Buffer            -> descriptor BUFFER
    STRUCTURED_BUFFER,               // StructuredBuffer       -> descriptor STRUCTURED_BUFFER
    BYTE_ADDRESS_BUFFER,             // ByteAddressBuffer      -> descriptor STRUCTURED_BUFFER
    STORAGE_BUFFER,                  // RWBuffer               -> descriptor STORAGE_BUFFER
    STORAGE_STRUCTURED_BUFFER,       // RWStructuredBuffer     -> descriptor STORAGE_STRUCTURED_BUFFER
    STORAGE_BYTE_ADDRESS_BUFFER,     // RWByteAddressBuffer    -> descriptor STORAGE_STRUCTURED_BUFFER
    CONSTANT_BUFFER                  // ConstantBuffer         -> descriptor CONSTANT_BUFFER
);
```

Texture views are richer because of mips, layers and planes:

```cpp
NriStruct(TextureViewDesc) {
    const NriPtr(Texture) texture;
    Nri(TextureView) type;
    NriOptional Nri(Format) format;  // UNKNOWN inherits the texture's format
    Nri(Dim_t) mipOffset;
    Nri(Dim_t) mipNum;               // REMAINING is fine
    Nri(Dim_t) layerOffset;
    Nri(Dim_t) layerNum;
    Nri(Dim_t) sliceOffset;
    Nri(Dim_t) sliceNum;
    Nri(PlaneBits) planes;
    Nri(ComponentMapping) components;
    NriOptional Nri(Layout) layout;  // overrides the expected layout without transitioning
};
```

```cpp
NriEnum(TextureView, uint8_t,
    // Shader resources
    TEXTURE,                 // Texture[1D/2D/3D](MS)
    TEXTURE_ARRAY,           // Texture[1D/2D](MS)Array
    TEXTURE_CUBE,            // TextureCube
    TEXTURE_CUBE_ARRAY,      // TextureCubeArray
    STORAGE_TEXTURE,         // RWTexture[1D/2D/3D](MS)
    STORAGE_TEXTURE_ARRAY,   // RWTexture[1D/2D](MS)Array
    SUBPASS_INPUT,           // SubpassInput

    // Host-only (attachments)
    COLOR_ATTACHMENT,
    DEPTH_STENCIL_ATTACHMENT,
    SHADING_RATE_ATTACHMENT
);
```

Views are created through `CoreInterface`:

```cpp
Descriptor* srv = nullptr;
NRI_CHECK(core.CreateTextureView(viewDesc, srv));   // note: no device argument
```

> **Note:** `CreateTextureView` and `CreateBufferView` do **not** take a `Device`. The device is
> implied by the resource you pass. This asymmetry with `CreateTexture` is deliberate — it keeps
> the call cheap.

---

## 4. Memory — the three levels

This is the part that trips everyone up. NRI gives you three ways to handle memory, and you pick
based on how much control you want.

### Level 1: committed (easiest, least control)

One call creates the resource **and** its memory:

```cpp
Buffer* buffer = nullptr;
NRI_CHECK(core.CreateCommittedBuffer(*device, desc, buffer));
```

Same for textures: `CreateCommittedTexture`. This is what you want for 90% of resources. NRI
allocates a dedicated block behind the scenes.

### Level 2: placed (control the allocation, not the batching)

```cpp
Memory* memory = nullptr;
NRI_CHECK(core.CreatePlacedBuffer(*device, desc, memory, buffer));
```

You get the `Memory` object back, so you can inspect it or share it. Useful when you need to know
exactly what was allocated.

### Level 3: manual Vulkan-style (full control)

This is the sequence the header documents step by step:

```cpp
// 1. Create the resource (no memory yet).
Buffer* buffer = nullptr;
NRI_CHECK(core.CreateBuffer(*device, desc, buffer));

// 2. Ask what memory it needs.
MemoryDesc memoryDesc = {};
core.GetBufferMemoryDesc(*buffer, MemoryLocation::DEVICE, memoryDesc);

// 3. Allocate that much memory.
AllocateMemoryDesc allocDesc = {
    .size = memoryDesc.size,
    .type = memoryDesc.type,
};
Memory* memory = nullptr;
NRI_CHECK(core.AllocateMemory(*device, allocDesc, memory));

// 4. Bind them together.
NRI_CHECK(core.BindBufferMemory(*buffer, *memory, 0));   // 0 = offset
```

Why would you do this? **Suballocation.** `MemoryDesc` has a field that tells you when batching is
legal:

```cpp
NriStruct(MemoryDesc) {
    uint64_t size;
    uint32_t alignment;
    Nri(MemoryType) type;
    bool mustBeDedicated;   // if true, this resource needs its own Memory object
};
```

If `mustBeDedicated` is false, you may pack several resources of the **same `MemoryType`** into one
`Memory` allocation at different offsets. That is how engines avoid allocating thousands of tiny
blocks.

The header gives the recipe:

> - use `Get[Resource]MemoryDesc` to get `MemoryDesc`
> - (optional) group returned `MemoryDesc`s by `MemoryType`, but **don't** group if `mustBeDedicated = true`
> - (optional) sort returned `MemoryDesc`s by alignment
> - call `AllocateMemory` (even if `mustBeDedicated = true`)
> - call `Bind[Resource]Memory` to bind resources to `Memory` objects

### The helper that does level 3 for you

`HelperInterface` implements the batching:

```cpp
ResourceGroupDesc groupDesc = {};
groupDesc.buffers = buffers;
groupDesc.bufferNum = bufferNum;
groupDesc.memoryLocation = MemoryLocation::DEVICE;

uint32_t allocNum = helper.CalculateAllocationNumber(*device, groupDesc);

Memory** allocations = new Memory*[allocNum];
NRI_CHECK(helper.AllocateAndBindMemory(*device, groupDesc, allocations));
```

That is the whole of level 3 in two calls.

---

## 5. Memory locations

```cpp
NriEnum(MemoryLocation, uint8_t,
    DEVICE,          // GPU-only, fastest, not host-visible
    DEVICE_UPLOAD,   // GPU-local but host-writable; falls back to HOST_UPLOAD if no device-upload heap
    HOST_UPLOAD,     // host-writable, used for staging uploads
    HOST_READBACK    // host-readable, used for staging readbacks
);
```

| You want | Use |
|---|---|
| Vertex/index/constant data read by the GPU | `DEVICE` |
| Data you write every frame from the CPU | `HOST_UPLOAD` then copy |
| Read pixels back | `HOST_READBACK` |
| Render targets | `DEVICE` |

`DEVICE_UPLOAD` is a "resizable BAR" style heap — GPU-local but CPU-writable. It falls back to
`HOST_UPLOAD` silently if the hardware has none, which is why the header calls it a "soft fallback".

---

## 6. Getting data in and out

### Host-visible buffers: map directly

```cpp
void* ptr = core.MapBuffer(*buffer, 0, WHOLE_SIZE);
memcpy(ptr, myData, byteCount);
core.UnmapBuffer(*buffer);
```

`WHOLE_SIZE` is a constant equal to 0, meaning "to the end".

### Staging: upload via a command buffer

For data going to `DEVICE` memory, you upload through a copy:

```cpp
core.CmdUploadBufferToTexture(*cmdBuffer, texture, textureRegion,
                              srcBuffer, srcDataLayout);
core.CmdReadbackTextureToBuffer(*cmdBuffer, dstBuffer, dstDataLayout,
                                srcTexture, srcTextureRegion);
```

These are *synchronous-looking* but they are command-buffer calls — they record a copy. You still
submit and wait.

### The easiest path: HelperInterface::UploadData

```cpp
NRI_CHECK(helper.UploadData(*graphicsQueue,
                            textureUploadDescs, textureUploadDescNum,
                            bufferUploadDescs, bufferUploadDescNum));
```

One call, and NRI creates the staging buffers, records the copies, submits, and waits. This is what
you want for asset loading. It is not what you want for per-frame streaming (that is
`StreamerInterface`, see [Extensions](08-extensions.md)).

### Synchronous host copies

For textures with `HOST_TRANSFER` usage:

```cpp
core.UploadHostMemoryToTexture(*texture, data, layout);
core.ReadbackTextureToHostMemory(*texture, outData, layout);
```

No command buffer involved — these block.

---

## 7. Alignment rules that will bite you

NRI's `DeviceDesc` reports the alignment constraints you must respect:

| Constraint | Where it matters |
|---|---|
| Constant buffer size | Must be a multiple of the device's constant-buffer alignment |
| Shader-resource buffer offset | `BufferViewDesc::offset` must satisfy `memoryAlignment.bufferShaderResourceOffset` |
| Texture row pitch | Row pitch must be aligned (often 256 bytes) for uploads |
| Allocation alignment | `MemoryDesc::alignment` — the maximum across resources bound to one `Memory` |

> **Warning:** A constant buffer that is *almost* aligned works on one driver and fails on another.
> Round sizes up to the alignment the device reports, not to a number you remember from Vulkan.

---

## 8. Destroying resources

```cpp
core.DestroyBuffer(buffer);    // destroys the resource, NOT the Memory it is bound to
core.DestroyTexture(texture);
core.DestroyDescriptor(view);
core.FreeMemory(memory);
```

> **Warning:** For level-3 memory, destroying the buffer does not free the memory. You must call
> `FreeMemory` yourself, and only after every resource bound into that block is destroyed.

For committed/placed resources, one call is enough.

---

## 9. What Prime-Engine needs from this page

Mapping onto the engine's planned renderer:

| Engine concept | NRI shape |
|---|---|
| `MeshResource` GPU buffers | `CreateCommittedBuffer` with `VERTEX | INDEX` |
| G-Buffer target | `CreateCommittedTexture` with `COLOR_ATTACHMENT | SHADER_RESOURCE` |
| Depth prepass target | `CreateCommittedTexture` with `DEPTH_STENCIL_ATTACHMENT | SHADER_RESOURCE` |
| Per-frame constants | `CreateCommittedBuffer` with `CONSTANT`, mapped each frame |
| Light segment array | `STORAGE_STRUCTURED_BUFFER` or a constant buffer, depending on size |
| Material data | Constant buffer, or a structured buffer indexed per draw |

The `mustBeDedicated` / batching story matters once the engine has many small resources — that is
when `HelperInterface::AllocateAndBindMemory` starts earning its keep.

Next: [Pipelines and shaders](04-pipelines-and-shaders.md).
