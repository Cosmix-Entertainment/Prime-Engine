# Pipelines and shaders

A pipeline is compiled shaders plus fixed-function state. Before you can draw anything you need
three things in this order:

1. A **pipeline layout** — what the pipeline expects (descriptor sets, root constants)
2. A **descriptor pool** and **descriptor sets** — the actual resources to bind
3. A **graphics pipeline** — shaders + raster/depth/blend state

This page walks all three.

---

## 1. Shaders

NRI does **not** compile shaders. You hand it bytecode.

```cpp
NriStruct(ShaderDesc) {
    Nri(StageBits) stage;           // VERTEX_SHADER, FRAGMENT_SHADER, COMPUTE_SHADER, ...
    const void* bytecode;           // SPIR-V, DXBC, DXIL, WGSL or metallib
    uint64_t size;                  // bytes
    NriOptional const char* entryPointName;  // required for DXIL/HLSL, ignored for SPIR-V

    // METAL: required for native metallib compute/mesh/task shaders, ignored otherwise
    NriOptional Nri(Dim_t) threadGroupSizeX;
    NriOptional Nri(Dim_t) threadGroupSizeY;
    NriOptional Nri(Dim_t) threadGroupSizeZ;
};
```

### Which bytecode format

The device tells you what it accepts. `DeviceDesc.features` reports:

```cpp
bool shaderBytecodeDXBC;       // DXBC can be passed to ShaderDesc::bytecode
bool shaderBytecodeDXIL;       // DXIL can be passed
bool shaderBytecodeSPIRV;      // SPIR-V can be passed (WGPU expects Vulkan 1.2 environment)
bool shaderBytecodeWGSL;       // WGSL can be passed
bool shaderBytecodeMETALLIB;   // native .metallib and pre-converted DXIL .metalbundle
```

On Linux/Vulkan you want **SPIR-V**. That is what Prime-Engine compiles to.

> **Note:** `entryPointName` is required for DXIL and HLSL-sourced bytecode, and **ignored** for
> SPIR-V. If you are SPIR-V-only you can leave it null.

### Writing shaders for NRI

NRI ships `Include/NRI.hlsl`, a header of macros that make HLSL bindings match NRI's register model:

```hlsl
// Textures, buffers, samplers, acceleration structures
NRI_RESOURCE(Texture2D<float4>, gTexture, t, 0, 0);
NRI_RESOURCE(Buffer<float2>, gBuffer, t, 1, 0);
NRI_RESOURCE(StructuredBuffer<MyStruct>, gStructuredBuffer, t, 2, 0);
NRI_RESOURCE(SamplerState, gLinearMipmapLinearSampler, s, 0, 0);

// Storage
NRI_RESOURCE(RWTexture2D<float4>, gStorageTexture, u, 0, 1);
NRI_RESOURCE(RWBuffer<float2>, gStorageBuffer, u, 1, 1);

// Constants
NRI_RESOURCE(cbuffer, Constants, b, 0, 3) {
    uint32_t gConst1;
    uint32_t gConst2;
};
```

The last two numbers are the register index and the register space. They map directly onto NRI's
`DescriptorRangeDesc::baseRegisterIndex` and `DescriptorSetDesc::registerSpace` — which is why
using these macros saves you from a whole class of "why is my binding empty" bugs.

### SPIR-V version note

If you compile HLSL/GLSL to SPIR-V with `slangc` or `glslang`, **target SPIR-V 1.3**. Newer SPIR-V
versions are rejected by some backends and drivers. The flag is usually `-profile spirv_1_3`.

---

## 2. Pipeline layout

The pipeline layout declares the interface between your shaders and your resources.

```cpp
NriStruct(PipelineLayoutDesc) {
    uint32_t rootRegisterSpace;         // must be unique, avoid big gaps

    const NriPtr(RootConstantDesc) rootConstants;
    uint32_t rootConstantNum;

    const NriPtr(RootDescriptorDesc) rootDescriptors;
    uint32_t rootDescriptorNum;

    const NriPtr(RootSamplerDesc) rootSamplers;
    uint32_t rootSamplerNum;

    const NriPtr(DescriptorSetDesc) descriptorSets;
    uint32_t descriptorSetNum;

    Nri(StageBits) shaderStages;
    Nri(PipelineLayoutBits) flags;
};
```

### The four binding mechanisms

| Mechanism | D3D12 name | VK equivalent | Cost |
|---|---|---|---|
| `rootConstants` | root constants | push constants | cheapest |
| `rootDescriptors` | root descriptor | push descriptor | cheap |
| `rootSamplers` | root sampler | — | cheap |
| `descriptorSets` | descriptor tables | descriptor sets | needs a pool |

**Start with root constants.** A few dozen bytes of per-draw data (transform matrix, colour) belong
in root constants — they are pushed with the command, not allocated from a heap.

```cpp
NriStruct(RootConstantDesc) {
    // see NRIDescs.h; declares size, register and stages
};
```

### Descriptor sets

```cpp
NriStruct(DescriptorSetDesc) {
    uint32_t registerSpace;                    // must be unique, avoid big gaps
    const NriPtr(DescriptorRangeDesc) ranges;
    uint32_t rangeNum;
};

NriStruct(DescriptorRangeDesc) {
    uint32_t baseRegisterIndex;                // the "t0"/"b0"/"u0" slot
    uint32_t descriptorNum;                    // max size if VARIABLE_SIZED_ARRAY
    Nri(DescriptorType) descriptorType;
    Nri(StageBits) shaderStages;
    Nri(DescriptorRangeBits) flags;
};
```

`DescriptorRangeBits`:

```cpp
NONE              = 0,
PARTIALLY_BOUND   = 1 << 0,   // some descriptors in the range may be invalid (needs tiers.resourceBinding >= 1)
ARRAY             = 1 << 1,   // descriptors form an array
VARIABLE_SIZED_ARRAY = ...    // size decided at allocation time
```

A typical layout — one set with a constant buffer and a texture:

```cpp
DescriptorRangeDesc ranges[2] = {};
ranges[0] = {
    .baseRegisterIndex = 0,
    .descriptorNum     = 1,
    .descriptorType    = DescriptorType::CONSTANT_BUFFER,
    .shaderStages      = StageBits::ALL,   // all shader stages
};
ranges[1] = {
    .baseRegisterIndex = 0,
    .descriptorNum     = 1,
    .descriptorType    = DescriptorType::TEXTURE,
    .shaderStages      = StageBits::FRAGMENT_SHADER,
};

DescriptorSetDesc setDesc = {
    .registerSpace = 0,
    .ranges        = ranges,
    .rangeNum      = 2,
};

PipelineLayoutDesc layoutDesc = {
    .rootRegisterSpace  = 1,       // root data lives in space 1, sets in space 0
    .descriptorSets     = &setDesc,
    .descriptorSetNum   = 1,
    .shaderStages       = StageBits::VERTEX_SHADER | StageBits::FRAGMENT_SHADER,
};

PipelineLayout* pipelineLayout = nullptr;
NRI_CHECK(core.CreatePipelineLayout(*device, layoutDesc, pipelineLayout));
```

### Descriptor types

```cpp
NriEnum(DescriptorType, uint8_t,
    // Sampler heap
    SAMPLER,

    // Resource heap
    MUTABLE,                    // proxy union for all non-sampler types (pool-only, cannot be created)

    // Optimized resources
    TEXTURE,                    // + typed, "t"
    STORAGE_TEXTURE,            // + typed, "u"
    INPUT_ATTACHMENT,
    BUFFER,                     // + typed, "t"
    STORAGE_BUFFER,             // + typed, "u"
    CONSTANT_BUFFER,            // - untyped, "b"
    STRUCTURED_BUFFER,          // - untyped, "t"
    STORAGE_STRUCTURED_BUFFER,  // - untyped, "u"
    ...
);
```

The comment column in the header tells you the HLSL register each maps to — that is the column to
read when a binding does not work.

---

## 3. Descriptor pool and sets

Descriptor sets are allocated from a pool:

```cpp
NriStruct(DescriptorPoolDesc) {
    uint32_t descriptorSetMaxNum;

    // Sampler heap
    uint32_t samplerMaxNum;

    // Resource heap
    uint32_t mutableMaxNum;

    // Optimized resources
    uint32_t constantBufferMaxNum;
    uint32_t textureMaxNum;
    uint32_t storageTextureMaxNum;
    uint32_t bufferMaxNum;
    uint32_t storageBufferMaxNum;
    uint32_t structuredBufferMaxNum;
    uint32_t storageStructuredBufferMaxNum;
    uint32_t accelerationStructureMaxNum;
    uint32_t inputAttachmentMaxNum;

    Nri(DescriptorPoolBits) flags;
};
```

Every count is a **maximum**, not a target. Over-allocate; it costs almost nothing.

```cpp
DescriptorPoolDesc poolDesc = {
    .descriptorSetMaxNum   = 16,
    .constantBufferMaxNum  = 16,
    .textureMaxNum         = 32,
};
DescriptorPool* pool = nullptr;
NRI_CHECK(core.CreateDescriptorPool(*device, poolDesc, pool));

DescriptorSet* sets[16] = {};
NRI_CHECK(core.AllocateDescriptorSets(*pool, *pipelineLayout,
                                      0,          // setIndex
                                      sets, 16,   // instanceNum
                                      0));        // variableDescriptorNum
```

### Filling a set

```cpp
NriStruct(UpdateDescriptorRangeDesc) {
    // Destination
    NriPtr(DescriptorSet) descriptorSet;
    uint32_t rangeIndex;
    uint32_t baseDescriptor;

    // Source
    const NriPtr(Descriptor) const* descriptors;   // all must be the same type
    uint32_t descriptorNum;
};
```

```cpp
UpdateDescriptorRangeDesc update = {};
update.descriptorSet   = sets[0];
update.rangeIndex      = 0;              // index into the set's ranges
update.baseDescriptor  = 0;
update.descriptors     = &myConstantBufferView;
update.descriptorNum   = 1;

core.UpdateDescriptorRanges(&update, 1);
```

> **Warning:** `rangeIndex` refers to the *range* declared in the `DescriptorSetDesc`, not to the
> register index. Getting these two confused produces a silent bind to the wrong slot.

---

## 4. The graphics pipeline

```cpp
NriStruct(GraphicsPipelineDesc) {
    const NriPtr(PipelineLayout) pipelineLayout;

    NriOptional const NriPtr(VertexInputDesc) vertexInput;
    Nri(InputAssemblyDesc) inputAssembly;
    Nri(RasterizationDesc) rasterization;
    NriOptional const NriPtr(MultisampleDesc) multisample;
    Nri(OutputMergerDesc) outputMerger;

    const NriPtr(ShaderDesc) shaders;
    uint32_t shaderNum;

    Nri(GraphicsPipelineBits) flags;
    Nri(Robustness) robustness;
    NriOptional const NriPtr(PipelineCache) cache;
};
```

### Vertex input

```cpp
NriStruct(VertexInputDesc) {
    const NriPtr(VertexAttributeDesc) attributes;
    uint8_t attributeNum;
    const NriPtr(VertexStreamDesc) streams;
    uint8_t streamNum;
};

NriStruct(VertexStreamDesc) {
    uint16_t bindingSlot;
    Nri(VertexStreamStepRate) stepRate;    // PER_VERTEX / PER_INSTANCE
    NriOptional uint16_t stride;
};

NriStruct(VertexAttributeDesc) {
    Nri(VertexAttributeD3D) d3d;   // HLSL semantic
    Nri(VertexAttributeVK) vk;     // SPIR-V location
    uint32_t offset;
    Nri(Format) format;
    uint16_t streamIndex;
};
```

A position+colour vertex:

```cpp
VertexStreamDesc stream = {
    .bindingSlot = 0,
    .stepRate    = VertexStreamStepRate::PER_VERTEX,
    .stride      = sizeof(Vertex),
};

VertexAttributeDesc attribs[2] = {
    { .vk = { .location = 0 }, .offset = 0,
      .format = Format::RGB32_SFLOAT, .streamIndex = 0 },   // position
    { .vk = { .location = 1 }, .offset = offsetof(Vertex, colour),
      .format = Format::RGBA32_SFLOAT, .streamIndex = 0 },  // colour
};

VertexInputDesc vertexInput = {
    .attributes   = attribs,
    .attributeNum = 2,
    .streams      = &stream,
    .streamNum    = 1,
};
```

> **Note:** `VertexAttributeDesc` has **both** a `d3d` and a `vk` field. On Vulkan only `vk.location`
> matters; on D3D12 only `d3d` matters. Fill in the one for your backend — the other is ignored.

### Input assembly

```cpp
NriStruct(InputAssemblyDesc) {
    Nri(Topology) topology;              // TRIANGLE_LIST, TRIANGLE_STRIP, LINE_LIST, POINT_LIST, ...
    uint8_t tessControlPointNum;
    Nri(PrimitiveRestart) primitiveRestart;
};
```

### Rasterization

```cpp
NriStruct(RasterizationDesc) {
    Nri(DepthBiasDesc) depthBias;
    Nri(FillMode) fillMode;              // SOLID / WIREFRAME
    Nri(CullMode) cullMode;              // NONE / FRONT / BACK
    bool frontCounterClockwise;
    bool depthClamp;
    bool lineSmoothing;
    bool conservativeRaster;
    bool shadingRate;
};
```

### Output merger

```cpp
NriStruct(OutputMergerDesc) {
    const NriPtr(ColorAttachmentDesc) colors;
    uint32_t colorNum;
    Nri(DepthAttachmentDesc) depth;
    Nri(StencilAttachmentDesc) stencil;
    Nri(Format) depthStencilFormat;
    Nri(LogicOp) logicOp;
    NriOptional uint32_t viewMask;
    NriOptional Nri(Multiview) multiview;
};

NriStruct(ColorAttachmentDesc) {
    Nri(Format) format;                  // MUST match the render target's format
    Nri(BlendDesc) colorBlend;
    Nri(BlendDesc) alphaBlend;
    Nri(ColorWriteBits) colorWriteMask;
    bool blendEnabled;
};

NriStruct(DepthAttachmentDesc) {
    Nri(CompareOp) compareOp;            // LESS, LESS_EQUAL, GREATER, ...
    bool write;
    bool boundsTest;
};
```

> **Warning:** `ColorAttachmentDesc::format` must match the texture you render into, exactly. A
> mismatch is one of the most common causes of "nothing draws and no error".

### Putting it together

```cpp
ShaderDesc shaders[2] = {};
shaders[0] = {
    .stage      = StageBits::VERTEX_SHADER,
    .bytecode   = vertexSpirv,
    .size       = vertexSpirvSize,
};
shaders[1] = {
    .stage      = StageBits::FRAGMENT_SHADER,
    .bytecode   = fragmentSpirv,
    .size       = fragmentSpirvSize,
};

ColorAttachmentDesc colorAttachment = {
    .format        = Format::BGRA8_UNORM,
    .colorWriteMask = ColorWriteBits::RGBA,
};

OutputMergerDesc outputMerger = {
    .colors            = &colorAttachment,
    .colorNum          = 1,
    .depthStencilFormat = depthFormat,   // UNKNOWN if no depth
};

RasterizationDesc raster = {
    .fillMode = FillMode::SOLID,
    .cullMode = CullMode::BACK,
    .frontCounterClockwise = false,
};

InputAssemblyDesc inputAssembly = {
    .topology = Topology::TRIANGLE_LIST,
};

GraphicsPipelineDesc pipelineDesc = {
    .pipelineLayout = pipelineLayout,
    .vertexInput    = &vertexInput,
    .inputAssembly  = inputAssembly,
    .rasterization  = raster,
    .outputMerger   = outputMerger,
    .shaders        = shaders,
    .shaderNum      = 2,
};

Pipeline* pipeline = nullptr;
NRI_CHECK(core.CreateGraphicsPipeline(*device, pipelineDesc, pipeline));
```

---

## 5. Compute pipelines

Simpler — no fixed-function state:

```cpp
ComputePipelineDesc computeDesc = {};
computeDesc.pipelineLayout = pipelineLayout;
computeDesc.shader         = &computeShaderDesc;

Pipeline* computePipeline = nullptr;
NRI_CHECK(core.CreateComputePipeline(*device, computeDesc, computePipeline));
```

Compute shaders on Metal need the thread group size in `ShaderDesc` (see the fields above), because
MSL has no `numthreads` attribute.

---

## 6. Pipeline cache

Compiling a pipeline is expensive. A cache stores the results:

```cpp
PipelineCacheDesc cacheDesc = {};
PipelineCache* cache = nullptr;
NRI_CHECK(core.CreatePipelineCache(*device, cacheDesc, cache));

// pass it when creating pipelines
pipelineDesc.cache = cache;

// persist it
uint64_t size = core.GetPipelineCacheData(*cache, nullptr, 0);   // query size
std::vector<uint8_t> blob(size);
core.GetPipelineCacheData(*cache, blob.data(), size);
```

> **Note:** `CreatePipelineCache` can return `OUT_OF_DATE` when loading a stale blob. That is not a
> failure — start over with an empty cache.

---

## 7. Binding at draw time

```cpp
core.CmdSetPipelineLayout(*cmdBuffer, BindPoint::GRAPHICS, *pipelineLayout);
core.CmdSetPipeline(*cmdBuffer, *pipeline);
core.CmdSetDescriptorSet(*cmdBuffer, setDesc);

// root constants (cheapest per-draw data)
SetRootConstantsDesc rc = {};
rc.rootConstantIndex = 0;
rc.data = &myPerDrawData;
rc.size = sizeof(myPerDrawData);
core.CmdSetRootConstants(*cmdBuffer, rc);
```

`SetDescriptorSetDesc`:

```cpp
NriStruct(SetDescriptorSetDesc) {
    uint32_t setIndex;                  // index into PipelineLayoutDesc::descriptorSets
    const NriPtr(DescriptorSet) descriptorSet;
    NriOptional Nri(BindPoint) bindPoint;
};
```

---

## 8. What Prime-Engine needs from this page

| Engine concept | NRI shape |
|---|---|
| Mesh vertex format | `VertexInputDesc` with position/normal/uv attributes |
| Per-draw transform | root constants (cheap, no pool needed) |
| Per-frame globals | one `CONSTANT_BUFFER` descriptor in a set |
| Light segment block | `CONSTANT_BUFFER` (if small) or `STORAGE_STRUCTURED_BUFFER` |
| Depth prepass pipeline | separate pipeline, depth-only output merger, `colorNum = 0` |
| Main pass pipeline | full output merger with colour attachments |

The depth prepass is worth calling out: it uses the **same vertex shader** as the main pass but a
different `OutputMergerDesc` — no colour attachments, depth write on. That is one extra pipeline
object, nothing more.

Next: [Command recording](05-command-recording.md).
