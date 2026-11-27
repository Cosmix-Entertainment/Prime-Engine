# Command recording

A command buffer is where you write down what the GPU should do. You record it on the CPU, submit
it to a queue, and the GPU executes it later. This page covers the whole lifecycle and every
command group you are likely to need.

---

## 1. The three objects

```
Queue  ──creates──►  CommandAllocator  ──creates──►  CommandBuffer
```

```cpp
CommandAllocator* cmdAllocator = nullptr;
NRI_CHECK(core.CreateCommandAllocator(*graphicsQueue, cmdAllocator));

CommandBuffer* cmdBuffer = nullptr;
NRI_CHECK(core.CreateCommandBuffer(*cmdAllocator, cmdBuffer));
```

Why the allocator exists: a command buffer's memory comes from somewhere, and in Vulkan that
somewhere is a `VkCommandPool`. Reusing an allocator avoids re-allocating that memory every frame.

> **Note:** `CreateCommandAllocator` takes a **queue**, not a device. The queue determines which
> queue family the allocator's memory is compatible with — you cannot submit a buffer from a
> graphics allocator to a copy queue.

---

## 2. Begin, record, end

```cpp
NRI_CHECK(core.BeginCommandBuffer(*cmdBuffer, *descriptorPool));
// ... commands ...
NRI_CHECK(core.EndCommandBuffer(*cmdBuffer));
```

`BeginCommandBuffer` takes an optional `DescriptorPool`:

```cpp
Nri(Result) (*BeginCommandBuffer)(NriRef(CommandBuffer) commandBuffer,
                                  const NriPtr(DescriptorPool) descriptorPool);
```

- Pass **`nullptr`** if you bind descriptor sets you allocated yourself (`CmdSetDescriptorSet`).
- Pass **a pool** if you want the command buffer to allocate sets from it on demand.

### Reusing a command buffer

A command buffer cannot be re-recorded while the GPU might still be executing it. The safe cycle is:

```cpp
core.QueueWaitIdle(*graphicsQueue);      // or wait on a fence
core.ResetCommandAllocator(*cmdAllocator);
core.BeginCommandBuffer(*cmdBuffer, nullptr);
// ... record again ...
core.EndCommandBuffer(*cmdBuffer);
```

> **Warning:** `ResetCommandAllocator` invalidates **every** command buffer allocated from it. If you
> have two buffers from one allocator, resetting frees both.

---

## 3. Binding state

### Pipeline and descriptors

```cpp
core.CmdSetPipelineLayout(*cmdBuffer, BindPoint::GRAPHICS, *pipelineLayout);
core.CmdSetPipeline(*cmdBuffer, *pipeline);

SetDescriptorSetDesc setDesc = {
    .setIndex      = 0,
    .descriptorSet = *mySet,
};
core.CmdSetDescriptorSet(*cmdBuffer, setDesc);

SetRootConstantsDesc rc = {
    .rootConstantIndex = 0,
    .data              = &perDrawData,
    .size              = sizeof(perDrawData),
};
core.CmdSetRootConstants(*cmdBuffer, rc);
```

### Vertex and index buffers

```cpp
void (*CmdSetVertexBuffers)(NriRef(CommandBuffer), uint32_t baseSlot,
                            const NriPtr(VertexBufferDesc), uint32_t vertexBufferNum);

NriStruct(VertexBufferDesc) {
    const NriPtr(Buffer) buffer;
    uint64_t offset;
    uint32_t stride;    // needs features.extendedDynamicState, else use VertexStreamDesc::stride
};
```

```cpp
VertexBufferDesc vb = {
    .buffer = vertexBuffer,
    .offset = 0,
    .stride = sizeof(Vertex),
};
core.CmdSetVertexBuffers(*cmdBuffer, 0, &vb, 1);

core.CmdSetIndexBuffer(*cmdBuffer, *indexBuffer, 0, IndexType::UINT32);
```

`IndexType` is `UINT16` or `UINT32` — pick it to match your index data, or you get garbage geometry.

### Viewport and scissor

```cpp
NriStruct(Viewport) {
    float x, y, width, height;
    float depthMin, depthMax;
    bool originBottomLeft;      // needs features.viewportOriginBottomLeft
};

Viewport viewport = {
    .x = 0, .y = 0,
    .width = (float)width, .height = (float)height,
    .depthMin = 0.0f, .depthMax = 1.0f,
    .originBottomLeft = false,
};
core.CmdSetViewports(*cmdBuffer, &viewport, 1);

NriStruct(Rect) {
    int16_t x, y;
    Nri(Dim_t) width, height;
};

Rect scissor = { .x = 0, .y = 0, .width = (Dim_t)width, .height = (Dim_t)height };
core.CmdSetScissors(*cmdBuffer, &scissor, 1);
```

> **Warning:** Forget `CmdSetViewports` and `CmdSetScissors` and you draw nothing — or draw into a
> zero-sized region. They are not implicitly set by `CmdBeginRendering`.

### Other dynamic state

```cpp
core.CmdSetStencilReference(*cmdBuffer, ref);
core.CmdSetDepthBounds(*cmdBuffer, min, max);       // needs features.depthBoundsTest
core.CmdSetBlendConstants(*cmdBuffer, rgba);
core.CmdSetDepthBias(*cmdBuffer, constant, slope, clamp);
core.CmdSetShadingRate(*cmdBuffer, rate, combiners); // needs tiers.shadingRate
```

---

## 4. Rendering — the modern pass model

NRI uses **dynamic rendering**: you declare attachments at record time rather than baking them into
a framebuffer object. This maps directly onto D3D12 and Vulkan 1.3, and removes an entire object
type from your engine.

```cpp
NriStruct(RenderingDesc) {
    const NriPtr(AttachmentDesc) colors;
    uint32_t colorNum;
    Nri(AttachmentDesc) depth;      // may be treated as depth-stencil
    Nri(AttachmentDesc) stencil;    // optional separation for MSAA resolve
    NriOptional const NriPtr(Descriptor) shadingRate;
    NriOptional uint32_t viewMask;
};

NriStruct(AttachmentDesc) {
    NriPtr(Descriptor) descriptor;      // attachment VIEW
    Nri(ClearValue) clearValue;
    Nri(LoadOp) loadOp;                 // LOAD / CLEAR
    Nri(StoreOp) storeOp;               // STORE / DISCARD / NONE
    Nri(ResolveOp) resolveOp;
    NriOptional NriPtr(Descriptor) resolveDst;
};
```

### A colour-only pass

```cpp
AttachmentDesc color = {
    .descriptor = colorView,            // a COLOR_ATTACHMENT texture view
    .clearValue = { .color = { .f = { 0.1f, 0.2f, 0.3f, 1.0f } } },
    .loadOp     = LoadOp::CLEAR,
    .storeOp    = StoreOp::STORE,
};

RenderingDesc rendering = {
    .colors   = &color,
    .colorNum = 1,
};

core.CmdBeginRendering(*cmdBuffer, rendering);
// draws
core.CmdEndRendering(*cmdBuffer);
```

### A pass with depth

```cpp
AttachmentDesc color = { .descriptor = colorView, .loadOp = LoadOp::CLEAR,
                         .storeOp = StoreOp::STORE,
                         .clearValue = { .color = { .f = { 0,0,0,1 } } } };

AttachmentDesc depth = {
    .descriptor = depthView,
    .loadOp     = LoadOp::CLEAR,
    .storeOp    = StoreOp::STORE,
    .clearValue = { .depthStencil = { .depth = 1.0f, .stencil = 0 } },
};

RenderingDesc rendering = {
    .colors   = &color,
    .colorNum = 1,
    .depth    = depth,
};
```

### The depth prepass pattern

A depth-only pass has **no colour attachments**:

```cpp
RenderingDesc prepass = {
    .colors   = nullptr,
    .colorNum = 0,
    .depth    = depthAttachment,
};
```

That is the whole difference from the main pass. Same vertex shader, different pipeline (depth write
on, colour write off), different `RenderingDesc`.

> **Note:** `AttachmentDesc::descriptor` must be a texture **view**, not a texture. Create it with
> `CreateTextureView` using `TextureView::COLOR_ATTACHMENT` or `DEPTH_STENCIL_ATTACHMENT`.
> Both the descriptor and `resolveDst` must remain valid until `CmdEndRendering`.

### Manual clears

```cpp
NriStruct(ClearAttachmentDesc) {
    Nri(ClearValue) value;
    Nri(PlaneBits) planes;
    uint8_t colorAttachmentIndex;
};

ClearAttachmentDesc clear = {
    .value = { .color = { .f = { 0, 0, 0, 1 } } },
    .colorAttachmentIndex = 0,
};
Rect rect = { .x = 0, .y = 0, .width = w, .height = h };
core.CmdClearAttachments(*cmdBuffer, &clear, 1, &rect, 1);
```

`loadOp = CLEAR` is almost always cheaper than `CmdClearAttachments`. Use the manual clear for
partial clears only.

---

## 5. Draws

```cpp
NriStruct(DrawDesc) {
    uint32_t vertexNum;
    uint32_t instanceNum;
    uint32_t baseVertex;
    uint32_t baseInstance;
};

NriStruct(DrawIndexedDesc) {
    uint32_t indexNum;
    uint32_t instanceNum;
    uint32_t baseIndex;
    int32_t  baseVertex;
    uint32_t baseInstance;
};
```

```cpp
// non-indexed
DrawDesc draw = { .vertexNum = 3, .instanceNum = 1 };
core.CmdDraw(*cmdBuffer, draw);

// indexed
DrawIndexedDesc drawIdx = { .indexNum = indexCount, .instanceNum = 1 };
core.CmdDrawIndexed(*cmdBuffer, drawIdx);
```

### Indirect draws

```cpp
void (*CmdDrawIndirect)(NriRef(CommandBuffer), const NriRef(Buffer) buffer,
                        uint64_t offset, uint32_t drawNum, uint32_t stride,
                        const NriPtr(Buffer) countBuffer, uint64_t countBufferOffset);
```

`buffer` holds `DrawDesc` / `DrawIndexedDesc` structures back to back, `stride` bytes apart. The
optional `countBuffer` holds a single `uint32_t` telling the GPU how many draws to execute — that is
what makes GPU-driven rendering possible.

> **Note:** The argument buffer needs `BufferUsageBits::ARGUMENT`. A buffer created without it will
> fail at submission.

For HLSL, `NRI.hlsl` provides `NRI_FILL_DRAW_DESC` and `NRI_FILL_DRAW_INDEXED_DESC` macros that lay
out the structure correctly for a compute shader to fill.

---

## 6. Compute

```cpp
NriStruct(DispatchDesc) {
    uint32_t workGroupNumX;
    uint32_t workGroupNumY;
    uint32_t workGroupNumZ;
};

DispatchDesc dispatch = { .workGroupNumX = 64, .workGroupNumY = 1, .workGroupNumZ = 1 };
core.CmdDispatch(*cmdBuffer, dispatch);

// indirect
core.CmdDispatchIndirect(*cmdBuffer, *argBuffer, 0);
```

> **Warning:** `workGroupNumX` is the number of **workgroups**, not threads. Divide your thread
> count by the group size (usually 64 or 128) and round up:
> `groups = (threads + 63) / 64`.

---

## 7. Copies and transfers

```cpp
// buffer -> buffer
core.CmdCopyBuffer(*cmdBuffer, *dst, dstOffset, *src, srcOffset, byteCount);

// texture -> texture
NriStruct(TextureRegionDesc) {
    Nri(Dim_t) x, y, z;
    Nri(Dim_t) width, height, depth;    // WHOLE_SIZE = the mip's full size
    Nri(Dim_t) mipOffset;
    Nri(Dim_t) layerOffset;
    Nri(PlaneBits) planes;
};

core.CmdCopyTexture(*cmdBuffer, *dstTexture, &dstRegion, *srcTexture, &srcRegion);

// upload / readback
core.CmdUploadBufferToTexture(*cmdBuffer, *dstTexture, dstRegion, *srcBuffer, srcDataLayout);
core.CmdReadbackTextureToBuffer(*cmdBuffer, *dstBuffer, dstDataLayout, *srcTexture, srcRegion);

// zero a buffer (D3D has no memset, NRI emulates it with copies)
core.CmdZeroBuffer(*cmdBuffer, *buffer, offset, size);

// resolve MSAA
core.CmdResolveTexture(*cmdBuffer, *dst, dstRegion, *src, srcRegion);

// clear a storage texture
core.CmdClearStorage(*cmdBuffer, *texture, clearValue, planes);
```

`BufferDataLayout` (used by upload/readback) describes row pitch and slice pitch — this is where the
256-byte alignment rule bites. See [Resources and memory](03-resources-and-memory.md#7-alignment-rules-that-will-bite-you).

---

## 8. Queries

```cpp
NriStruct(QueryPoolDesc) {
    Nri(QueryType) type;
    uint32_t queryNum;
};

QueryPool* queryPool = nullptr;
NRI_CHECK(core.CreateQueryPool(*device, queryPoolDesc, queryPool));

core.CmdResetQueries(*cmdBuffer, *queryPool, 0, count);
core.CmdBeginQuery(*cmdBuffer, *queryPool, index);
core.CmdEndQuery(*cmdBuffer, *queryPool, index);
core.CmdCopyQueries(*cmdBuffer, *queryPool, first, count, *dstBuffer, offset, stride);

// host-side: how big is one query result?
uint32_t querySize = core.GetQuerySize(*queryPool);
```

Timestamps are the most common use: `CmdBeginQuery` / `CmdEndQuery` around a pass, then read the
buffer back to measure GPU time.

> **Note:** `GetCalibratedTimestamps` maps GPU timestamps onto the host clock — useful when you want
> to correlate a GPU spike with something in your application log.

---

## 9. Annotations

```cpp
core.CmdBeginAnnotation(*cmdBuffer, "Shadow Pass", NriBgra(255, 128, 0));
core.CmdEndAnnotation(*cmdBuffer);
core.CmdAnnotation(*cmdBuffer, "point light", NriBgra(0, 255, 255));   // instantaneous
```

These show up in Nsight, PIX and RenderDoc as named ranges. Costs nothing when no profiler is
attached, and saves an enormous amount of guessing when one is.

---

## 10. A complete frame

Putting pages 4, 5 and 6 together:

```cpp
// ---- per frame ----
uint32_t textureIndex = 0;
NRI_CHECK(swapInterface.AcquireNextTexture(*swapChain, *acquireSemaphore, textureIndex));
Texture* backBuffer = swapChainTextures[textureIndex];

NRI_CHECK(core.ResetCommandAllocator(*cmdAllocator));
NRI_CHECK(core.BeginCommandBuffer(*cmdBuffer, *descriptorPool));

// 1. Transition the backbuffer to a colour attachment.
TextureBarrierDesc toAttachment = {
    .texture = backBuffer,
    .before  = { .access = AccessBits::NONE, .layout = Layout::UNDEFINED,
                 .stages = StageBits::NONE },
    .after   = { .access = AccessBits::COLOR_ATTACHMENT_WRITE,
                 .layout = Layout::COLOR_ATTACHMENT,
                 .stages = StageBits::COLOR_ATTACHMENT },
    .mipNum  = 1,
    .layerNum = 1,
};
BarrierDesc barriers = { .textures = &toAttachment, .textureNum = 1 };
core.CmdBarrier(*cmdBuffer, barriers);

// 2. Depth prepass.
core.CmdSetPipelineLayout(*cmdBuffer, BindPoint::GRAPHICS, *pipelineLayout);
core.CmdSetPipeline(*cmdBuffer, *depthPrepassPipeline);
core.CmdSetViewports(*cmdBuffer, &viewport, 1);
core.CmdSetScissors(*cmdBuffer, &scissor, 1);
core.CmdSetVertexBuffers(*cmdBuffer, 0, &vb, 1);
core.CmdSetIndexBuffer(*cmdBuffer, *indexBuffer, 0, IndexType::UINT32);

RenderingDesc prepass = { .colorNum = 0, .depth = depthAttachment };
core.CmdBeginRendering(*cmdBuffer, prepass);
DrawIndexedDesc draw = { .indexNum = indexCount, .instanceNum = 1 };
core.CmdDrawIndexed(*cmdBuffer, draw);
core.CmdEndRendering(*cmdBuffer);

// 3. Main pass.
core.CmdSetPipeline(*cmdBuffer, *mainPipeline);
RenderingDesc mainPass = { .colors = &colorAttachment, .colorNum = 1, .depth = depthAttachment };
core.CmdBeginRendering(*cmdBuffer, mainPass);
core.CmdDrawIndexed(*cmdBuffer, draw);
core.CmdEndRendering(*cmdBuffer);

// 4. Transition the backbuffer to present.
TextureBarrierDesc toPresent = {
    .texture = backBuffer,
    .before  = { .access = AccessBits::COLOR_ATTACHMENT_WRITE,
                 .layout = Layout::COLOR_ATTACHMENT,
                 .stages = StageBits::COLOR_ATTACHMENT },
    .after   = { .access = AccessBits::NONE, .layout = Layout::PRESENT,
                 .stages = StageBits::NONE },
    .mipNum  = 1,
    .layerNum = 1,
};
BarrierDesc presentBarrier = { .textures = &toPresent, .textureNum = 1 };
core.CmdBarrier(*cmdBuffer, presentBarrier);

NRI_CHECK(core.EndCommandBuffer(*cmdBuffer));

// 5. Submit and present.
// ... see Synchronization ...
```

The two barriers around the frame are the ones people forget. Without them you get a black screen,
a validation error, or intermittent corruption depending on the driver.

Next: [Synchronization](06-synchronization.md) explains exactly what those barriers mean.
