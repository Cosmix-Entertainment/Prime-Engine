# Synchronization

This is the page that separates "my renderer works" from "my renderer works on every driver". NRI
gives you two mechanisms and no automation:

- **Barriers** — order GPU work against GPU work
- **Fences** — order GPU work against the CPU

Get these wrong and you get corruption that appears only on some drivers, some resolutions, or
every other frame.

---

## 1. Why barriers exist

A GPU runs commands out of order and overlaps them aggressively. If you write a texture in pass A
and read it in pass B, nothing in the hardware guarantees A finished before B started — unless you
say so.

A barrier is that statement. It tells the driver three things:

| Field | Question it answers |
|---|---|
| `before.access` | how was this resource used *before*? |
| `before.layout` | what layout was it in? (Vulkan-only concept) |
| `before.stages` | which pipeline stages touched it? |
| `after.access` | how will it be used *after*? |
| `after.layout` | what layout should it move to? |
| `after.stages` | which stages will touch it? |

D3D12 calls this "enhanced barriers"; Vulkan calls it an image memory barrier plus a pipeline
barrier. NRI unifies them.

---

## 2. The barrier structures

```cpp
NriStruct(AccessStage) {
    Nri(AccessBits) access;
    Nri(StageBits) stages;
};

NriStruct(AccessLayoutStage) {
    Nri(AccessBits) access;
    Nri(Layout) layout;        // Vulkan layout - NRI tracks it for you
    Nri(StageBits) stages;
};
```

Three kinds of barrier, all submitted through one call:

```cpp
NriStruct(BarrierDesc) {
    const NriPtr(GlobalBarrierDesc) globals;
    uint32_t globalNum;

    const NriPtr(BufferBarrierDesc) buffers;
    uint32_t bufferNum;

    const NriPtr(TextureBarrierDesc) textures;
    uint32_t textureNum;
};
```

### Global barrier — no resource

```cpp
NriStruct(GlobalBarrierDesc) {
    Nri(AccessStage) before;
    Nri(AccessStage) after;
};
```

Use it when you need an ordering point but no specific resource changes. Example: compute writes a
buffer that a draw reads, and you are already barrier-ing the buffer separately — the global barrier
covers "everything else".

### Buffer barrier

```cpp
NriStruct(BufferBarrierDesc) {
    NriPtr(Buffer) buffer;
    Nri(AccessStage) before;
    Nri(AccessStage) after;

    // Only for ownership transfers of shared buffers to/from an external user
    NriOptional NriPtr(Queue) srcQueue;
    NriOptional NriPtr(Queue) dstQueue;
};
```

### Texture barrier

```cpp
NriStruct(TextureBarrierDesc) {
    NriPtr(Texture) texture;
    Nri(AccessLayoutStage) before;
    Nri(AccessLayoutStage) after;

    Nri(Dim_t) mipOffset;
    Nri(Dim_t) mipNum;      // can be REMAINING
    Nri(Dim_t) layerOffset;
    Nri(Dim_t) layerNum;    // can be REMAINING
    Nri(PlaneBits) planes;

    NriOptional NriPtr(Queue) srcQueue;
    NriOptional NriPtr(Queue) dstQueue;
};
```

---

## 3. Access bits

```cpp
NriBits(AccessBits, uint32_t,
    NONE                            = 0,

    // Buffer
    INDEX_BUFFER                    = 1 << 0,   // R    INDEX_INPUT
    VERTEX_BUFFER                   = 1 << 1,   // R    VERTEX_SHADER
    CONSTANT_BUFFER                 = 1 << 2,   // R    ALL_SHADERS
    ARGUMENT_BUFFER                 = 1 << 3,   // R    INDIRECT
    SCRATCH_BUFFER                  = 1 << 4,   // RW   ACCELERATION_STRUCTURE, MICROMAP

    // Attachment
    COLOR_ATTACHMENT_READ           = 1 << 5,   // R    COLOR_ATTACHMENT
    COLOR_ATTACHMENT_WRITE          = 1 << 6,   //  W   COLOR_ATTACHMENT
    DEPTH_STENCIL_ATTACHMENT_READ   = 1 << 7,
    DEPTH_STENCIL_ATTACHMENT_WRITE  = 1 << 8,
    SHADING_RATE_ATTACHMENT         = 1 << 9,
    INPUT_ATTACHMENT                = 1 << 10,  // R    FRAGMENT_SHADER

    // Shader
    SHADER_RESOURCE                 = 1 << 15,  // R    ALL_SHADERS
    SHADER_RESOURCE_STORAGE         = 1 << 16,  // RW   ALL_SHADERS, CLEAR_STORAGE

    // Copy
    COPY_SOURCE                     = 1 << 18,
    COPY_DESTINATION                = 1 << 19,
    ...
);
```

The header's comment column is the useful part: it tells you which `StageBits` are compatible with
each access bit. Getting the pairing wrong is a validation error at best, a hang at worst.

---

## 4. Stage bits

```cpp
NriBits(StageBits, uint32_t,
    // Special
    ALL                             = 0,          // lazy default for barriers
    NONE                            = 0x7FFFFFFF,

    // Graphics
    INDEX_INPUT                     = 1 << 0,
    VERTEX_SHADER                   = 1 << 1,
    TESS_CONTROL_SHADER             = 1 << 2,
    TESS_EVALUATION_SHADER          = 1 << 3,
    GEOMETRY_SHADER                 = 1 << 4,
    TASK_SHADER                     = 1 << 5,
    MESH_SHADER                     = 1 << 6,
    FRAGMENT_SHADER                 = 1 << 7,
    DEPTH_STENCIL_ATTACHMENT        = 1 << 8,
    COLOR_ATTACHMENT                = 1 << 9,

    // Compute
    COMPUTE_SHADER                  = 1 << 11,

    // Ray tracing
    RAYGEN_SHADER                   = 1 << 12,
    ...

    // Copy
    COPY                            = 1 << 22,
    CLEAR_STORAGE                   = 1 << 23,
);
```

> **Tip:** `StageBits::ALL` (which is 0) is the safe default. It is *less* efficient than naming the
> exact stages because the driver must flush everything — but it is correct, and correctness first.
> Narrow it once you know it works.

---

## 5. Vulkan layouts

NRI tracks layouts for you, but you still name them:

```cpp
NriEnum(Layout, uint8_t,
    UNDEFINED,                          // contents are undefined; first use
    GENERAL,                            // all access (needed for SIMULTANEOUS sharing)
    PRESENT,                            // ready to present

    // Attachments
    COLOR_ATTACHMENT,
    DEPTH_STENCIL_ATTACHMENT,
    DEPTH_READONLY_STENCIL_ATTACHMENT,
    DEPTH_ATTACHMENT_STENCIL_READONLY,
    DEPTH_STENCIL_READONLY,
    SHADING_RATE_ATTACHMENT,
    INPUT_ATTACHMENT,

    // Shader
    SHADER_RESOURCE,
    SHADER_RESOURCE_STORAGE,

    // Copy
    COPY_SOURCE,
    COPY_DESTINATION,
    ...
);
```

> **Note:** On D3D12 layouts are mostly ignored (enhanced barriers express the same thing through
> access bits). You still fill them in, because the same code must run on Vulkan.

---

## 6. The barrier you will write most often

### Backbuffer → attachment

```cpp
TextureBarrierDesc toAttachment = {
    .texture = backBuffer,
    .before  = {
        .access = AccessBits::NONE,
        .layout = Layout::UNDEFINED,     // first use this frame
        .stages = StageBits::NONE,
    },
    .after   = {
        .access = AccessBits::COLOR_ATTACHMENT_WRITE,
        .layout = Layout::COLOR_ATTACHMENT,
        .stages = StageBits::COLOR_ATTACHMENT,
    },
    .mipNum   = 1,
    .layerNum = 1,
};

BarrierDesc barrier = { .textures = &toAttachment, .textureNum = 1 };
core.CmdBarrier(*cmdBuffer, barrier);
```

### Attachment → present

```cpp
TextureBarrierDesc toPresent = {
    .texture = backBuffer,
    .before  = { .access = AccessBits::COLOR_ATTACHMENT_WRITE,
                 .layout = Layout::COLOR_ATTACHMENT,
                 .stages = StageBits::COLOR_ATTACHMENT },
    .after   = { .access = AccessBits::NONE,
                 .layout = Layout::PRESENT,
                 .stages = StageBits::NONE },
    .mipNum   = 1,
    .layerNum = 1,
};
```

### Attachment → shader read (G-Buffer pattern)

```cpp
TextureBarrierDesc toShaderRead = {
    .texture = gbufferAlbedo,
    .before  = { .access = AccessBits::COLOR_ATTACHMENT_WRITE,
                 .layout = Layout::COLOR_ATTACHMENT,
                 .stages = StageBits::COLOR_ATTACHMENT },
    .after   = { .access = AccessBits::SHADER_RESOURCE,
                 .layout = Layout::SHADER_RESOURCE,
                 .stages = StageBits::FRAGMENT_SHADER },
    .mipNum   = 1,
    .layerNum = 1,
};
```

That last one is the heart of a hybrid renderer: geometry writes the G-Buffer, then lighting reads
it. Without this barrier the lighting pass reads whatever was in the texture before.

### Upload → shader read

```cpp
BufferBarrierDesc uploaded = {
    .buffer = vertexBuffer,
    .before = { .access = AccessBits::COPY_DESTINATION, .stages = StageBits::COPY },
    .after  = { .access = AccessBits::VERTEX_BUFFER,     .stages = StageBits::VERTEX_SHADER },
};
```

---

## 7. Batching barriers

You can submit several at once — that is cheaper than separate calls:

```cpp
TextureBarrierDesc textureBarriers[2] = { /* ... */ };
BufferBarrierDesc  bufferBarriers[1]  = { /* ... */ };
GlobalBarrierDesc  globalBarrier      = {
    .before = { .access = AccessBits::SHADER_RESOURCE_STORAGE, .stages = StageBits::COMPUTE_SHADER },
    .after  = { .access = AccessBits::SHADER_RESOURCE,         .stages = StageBits::FRAGMENT_SHADER },
};

BarrierDesc barrier = {
    .globals   = &globalBarrier,
    .globalNum = 1,
    .buffers   = bufferBarriers,
    .bufferNum = 1,
    .textures  = textureBarriers,
    .textureNum = 2,
};
core.CmdBarrier(*cmdBuffer, barrier);
```

---

## 8. Fences — GPU to CPU

A fence is a counter the GPU increments when it reaches a point. The host can wait for a value.

```cpp
NriStruct(FenceDesc) {
    uint64_t initialValue;
    NriOptional bool shared;
};

FenceDesc fenceDesc = { .initialValue = 0 };
Fence* fence = nullptr;
NRI_CHECK(core.CreateFence(*device, fenceDesc, fence));
```

### Signal on submit, wait on host

```cpp
NriStruct(FenceSubmitDesc) {
    NriPtr(Fence) fence;
    uint64_t value;
    Nri(StageBits) stages;      // when the fence becomes visible
};

FenceSubmitDesc signal = {
    .fence  = fence,
    .value  = 1,
    .stages = StageBits::ALL,
};

QueueSubmitDesc submit = {};
submit.commandBuffers   = &cmdBuffer;
submit.commandBufferNum = 1;
submit.signalFences     = &signal;
submit.signalFenceNum   = 1;

NRI_CHECK(core.QueueSubmit(*graphicsQueue, submit));

// Block the CPU until the GPU reaches value 1.
core.Wait(*fence, 1);
```

### The frame-in-flight pattern

Never wait for the GPU every frame — you lose all overlap. Instead keep N frames in flight:

```cpp
constexpr uint32_t kFramesInFlight = 2;

Fence* frameFences[kFramesInFlight];
uint64_t frameValues[kFramesInFlight] = {};
uint32_t frameIndex = 0;

// each frame:
uint64_t nextValue = ++frameValues[frameIndex];

// Wait only for the frame that used this slot LAST time.
if (frameValues[frameIndex] > 1)
    core.Wait(*frameFences[frameIndex], frameValues[frameIndex] - 1);

// ... record and submit, signalling nextValue ...

frameIndex = (frameIndex + 1) % kFramesInFlight;
```

That is the whole idea: you are two frames behind the GPU, which is enough to keep it busy without
stalling the CPU.

> **Tip:** `GetFenceValue(fence)` reads the current value without waiting. Useful for a non-blocking
> "is the GPU done?" check.

### Waiting for everything

```cpp
core.QueueWaitIdle(*graphicsQueue);   // drain one queue
core.DeviceWaitIdle(*device);         // drain everything
```

These are correct but slow — they stall the pipeline completely. Use them at startup, at shutdown,
and when you genuinely must synchronise (like reading back a screenshot).

---

## 9. Queue submission

```cpp
NriStruct(QueueSubmitDesc) {
    const NriPtr(FenceSubmitDesc) waitFences;
    uint32_t waitFenceNum;

    const NriPtr(CommandBuffer) const* commandBuffers;
    uint32_t commandBufferNum;

    const NriPtr(FenceSubmitDesc) signalFences;
    uint32_t signalFenceNum;

    NriOptional const NriPtr(SwapChain) swapChain;   // required if NRILowLatency is on
    NriOptional uint64_t presentId;
};
```

A submit can **wait** on fences before running and **signal** fences after:

```cpp
QueueSubmitDesc submit = {};
submit.waitFences     = &waitForAcquire;   // don't start until the image is available
submit.waitFenceNum   = 1;
submit.commandBuffers = &cmdBuffer;
submit.commandBufferNum = 1;
submit.signalFences   = &signalRenderDone;
submit.signalFenceNum = 1;
```

> **Warning:** Waiting and signalling the *same* fence in one submit is a deadlock. Wait on frame N−1's
> fence, signal frame N's.

---

## 10. Binary semaphores for the swapchain

The swapchain needs binary semaphores (acquire and release), not timeline fences. NRI handles this
with a flag:

```cpp
FenceDesc semaphoreDesc = {
    .initialValue = 0,
    // "SWAPCHAIN_SEMAPHORE" creates a binary semaphore - see NRISwapChain.h
};
```

`AcquireNextTexture` and `QueuePresent` take these semaphores:

```cpp
NRI_CHECK(swapInterface.AcquireNextTexture(*swapChain, *acquireSemaphore, textureIndex));
// ... submit with waitFences = acquireSemaphore ...
NRI_CHECK(swapInterface.QueuePresent(*swapChain, *releaseSemaphore, presentId));
```

See [Swapchain and presentation](07-swapchain-and-present.md) for the full loop.

---

## 11. A checklist

Before you ship anything, verify:

- [ ] Every texture has a barrier before first use (`UNDEFINED` → something)
- [ ] Every render target has a barrier before `CmdBeginRendering`
- [ ] Every read-after-write has a barrier (`COLOR_ATTACHMENT_WRITE` → `SHADER_RESOURCE`)
- [ ] The backbuffer has a barrier to `PRESENT` before `QueuePresent`
- [ ] Uploads have `COPY_DESTINATION` → usage barriers
- [ ] Fences are waited on before re-recording a command buffer
- [ ] `nriReportLiveObjects` prints nothing at shutdown

> **Tip:** Turn on `enableNRIValidation` and `enableGraphicsAPIValidation` while developing. The
> validation layer catches missing barriers, wrong layouts, and descriptor mismatches — exactly the
> bugs that are otherwise invisible until a different driver exposes them.

Next: [Swapchain and presentation](07-swapchain-and-present.md).
