# Pitfalls

Every mistake on this page cost someone real time. Each entry gives the **symptom** first, because
that is what you will actually see, then the cause and the fix.

Bookmark this page. You will come back to it.

---

## 1. Nothing draws, no error at all

### Symptom
`CmdDraw` is called, `QueueSubmit` returns `SUCCESS`, the window opens — and it is the clear colour.

### Causes, in order of likelihood

**a) `ColorAttachmentDesc::format` does not match the render target.**

The pipeline was built for `BGRA8_UNORM` but the swapchain gave you `RGBA8_UNORM`. The draw is
silently discarded. No validation error on some drivers.

```cpp
// WRONG
ColorAttachmentDesc color = { .format = Format::BGRA8_UNORM };   // hardcoded

// RIGHT
TextureDesc backbufferDesc = core.GetTextureDesc(*swapchainTextures[0]);
ColorAttachmentDesc color = { .format = backbufferDesc.format }; // queried
```

**b) Missing viewport or scissor.**

`CmdSetViewports` and `CmdSetScissors` are **not** implicit. Without them the viewport may be
zero-sized.

```cpp
Viewport viewport = { .x = 0, .y = 0, .width = (float)w, .height = (float)h,
                      .depthMin = 0.0f, .depthMax = 1.0f };
core.CmdSetViewports(*cmdBuffer, &viewport, 1);

Rect scissor = { .x = 0, .y = 0, .width = (Dim_t)w, .height = (Dim_t)h };
core.CmdSetScissors(*cmdBuffer, &scissor, 1);
```

**c) Depth test rejects everything.**

`DepthAttachmentDesc::compareOp = LESS` with a cleared depth of `0.0` rejects every fragment. Depth
must be cleared to `1.0` for `LESS` to work.

```cpp
.depth = { .descriptor = depthView, .loadOp = LoadOp::CLEAR,
           .clearValue = { .depthStencil = { .depth = 1.0f } } },
```

**d) Culling the wrong face.**

`CullMode::BACK` with `frontCounterClockwise = false` culls triangles wound the opposite way to what
your loader produces. Try `CullMode::NONE` to isolate it.

**e) No barrier before `CmdBeginRendering`.**

The texture is still in whatever layout it was in. Vulkan silently discards rendering to a texture not
in `COLOR_ATTACHMENT` layout.

**f) Vertex stride wrong.**

`VertexStreamDesc::stride` smaller than `sizeof(Vertex)` reads garbage positions, often putting
geometry outside the frustum.

---

## 2. Black screen on the swapchain only

### Symptom
Offscreen rendering works (you can read pixels back), but the window is black.

### Cause
Missing the barrier to `Layout::PRESENT`.

```cpp
TextureBarrierDesc toPresent = {
    .texture = backBuffer,
    .before  = { .access = AccessBits::COLOR_ATTACHMENT_WRITE,
                 .layout = Layout::COLOR_ATTACHMENT,
                 .stages = StageBits::COLOR_ATTACHMENT },
    .after   = { .access = AccessBits::NONE,
                 .layout = Layout::PRESENT,
                 .stages = StageBits::NONE },
    .mipNum = 1, .layerNum = 1,
};
```

Without it the compositor receives an image in the wrong layout and shows nothing.

---

## 3. Window opens but never appears

### Symptom
Process runs, logs say the swapchain was created, but no window is visible.

### Cause
Passing the **wrong native handles**. On a Wayland desktop with XWayland, SDL may hand you either
Wayland or X11 pointers. Using the wrong ones gives a surface nothing ever composites.

```cpp
const char* driver = SDL_GetCurrentVideoDriver();   // ask, do not assume
if (strcmp(driver, "wayland") == 0) {
    nriWindow.wayland.display = wlDisplay;
    nriWindow.wayland.surface = wlSurface;
} else {
    nriWindow.x11.dpy = x11Display;
    nriWindow.x11.window = x11Window;
}
```

**No error is reported.** This is the single most confusing failure in the whole API, because
everything *looks* successful.

---

## 4. `*** buffer overflow detected ***` at exit

### Symptom
Everything renders correctly, then the process crashes on shutdown — often with a heap corruption
message rather than a clean segfault.

### Cause
**Teardown order.** A GPU device must be released *before* the window system it draws into.

```cpp
// WRONG: destroy the window first
SDL_DestroyWindow(window);
swapInterface.DestroySwapChain(swapChain);   // now presenting to freed memory
nriDestroyDevice(device);

// RIGHT: drain, destroy swapchain, destroy device, THEN the window
core.DeviceWaitIdle(*device);
swapInterface.DestroySwapChain(swapChain);
// ... other objects ...
nriDestroyDevice(device);
SDL_DestroyWindow(window);
```

This is the same class of bug Prime-Engine hit before: a GPU device released after the window system
it draws into leaves the driver writing to freed memory.

---

## 5. Infinite recursion in `SDL_CreateMutex`

### Symptom
Immediate SIGSEGV inside `malloc`, stack shows `SDL_CreateMutex → SDL_CreateSemaphore →
SDL_CreateMutex → ...` forever.

### Cause
This is an SDL static-link pitfall, but it belongs here because Prime-Engine links SDL statically.
Both `src/thread/generic/SDL_sys*.c` and `src/thread/pthread/SDL_sys*.c` were compiled. The generic
mutex is implemented in terms of the public `SDL_CreateSemaphore`, and the generic semaphore in terms
of the public `SDL_CreateMutex` — so with both present, the public symbols resolve into each other
forever.

**Fix:** exclude `src/thread/generic/SDL_sys*.c` on Linux. The pthread directory provides all six
(cond, mutex, rwlock, sem, thread, tls).

---

## 6. `undefined reference to SDL_..._REAL`

### Symptom
Linking a static SDL build fails with hundreds of `_REAL` symbols.

### Cause
`SDL_DYNAMIC_API` is on. It builds a jump table holding a pointer to every exported function — 1327
of them. A static archive only pulls objects you reference, so the table demands symbols that were
never linked in.

**Fix:** hand-edit `src/dynapi/SDL_dynapi.h` and set `SDL_DYNAMIC_API 0`. SDL's own comment says this
is required for static linking. It means no drop-in SDL upgrade later — a deliberate trade.

---

## 7. `multiple definition of ...`

### Symptom
Linking objects directly (not through an archive) fails with duplicate symbols.

### Cause
Both a real backend and its dummy fallback were compiled. With DBus off, `dialog/dummy`,
`locale/dummy`, `misc/dummy` and `tray/dummy` are the correct ones — but the `unix` variants are not
fully guarded and define the same symbols anyway.

**Fix:** compile one variant per subsystem. The archive route hides this because `ar` only pulls
referenced objects; direct `.o` linking exposes it.

---

## 8. `token '@' is not valid in preprocessor expressions`

### Symptom
Compiling SDL fails immediately on a generated config header.

### Cause
`SDL_build_config.h` was generated from the `.cmake` template but `@VAR@` placeholders were left in
place. Those are version numbers CMake computes from pkg-config.

**Fix:** substitute real values. `SDL_XKBCOMMON_VERSION_MAJOR`, `SDL_LIBDECOR_VERSION_MAJOR` and
`SDL_DEFAULT_ASSERT_LEVEL` are the ones that matter.

---

## 9. `NOT_READY` treated as a fatal error

### Symptom
Resizing the window crashes.

### Cause
A blanket `if (result != SUCCESS) abort();`. `NOT_READY` and `OUT_OF_DATE` are **normal** during
resize.

```cpp
Result r = swapInterface.AcquireNextTexture(*swapChain, *acquireSemaphore, index);
if (r == Result::NOT_READY) return;      // skip the frame
if (r == Result::OUT_OF_DATE) { recreateSwapChain(); return; }
NRI_CHECK(r);
```

---

## 10. Descriptor set bound to the wrong slot

### Symptom
A shader reads the wrong resource — a texture where a constant buffer should be, or garbage.

### Cause
Confusing `rangeIndex` with `baseRegisterIndex`.

`UpdateDescriptorRangeDesc::rangeIndex` refers to the **index of the range** in the
`DescriptorSetDesc` array, not to the register slot.

```cpp
// DescriptorSetDesc has ranges[0] = constant buffer, ranges[1] = texture
UpdateDescriptorRangeDesc update = {};
update.rangeIndex = 1;          // the SECOND range (the texture), not register 1
```

---

## 11. Constant buffer alignment

### Symptom
Works on one driver, fails on another, or produces garbage constants.

### Cause
Constant buffer size not rounded to the device's alignment.

```cpp
// Round up to the alignment the device reports, never to a remembered number.
uint64_t alignedSize = (rawSize + alignment - 1) & ~(alignment - 1);
```

---

## 12. `ResetCommandAllocator` invalidating live buffers

### Symptom
Random corruption, or commands from a previous frame re-executing.

### Cause
`ResetCommandAllocator` invalidates **every** command buffer allocated from it, including ones the
GPU may still be using.

**Fix:** wait on a fence before resetting.

```cpp
core.Wait(*frameFence, lastSubmittedValue);
core.ResetCommandAllocator(*cmdAllocator);
```

---

## 13. Deadlock waiting and signalling the same fence

### Symptom
`QueueSubmit` never returns.

### Cause
The same fence appears in both `waitFences` and `signalFences` of one submit.

**Fix:** wait on frame N−1's fence, signal frame N's.

---

## 14. Compute dispatch doing nothing

### Symptom
`CmdDispatch` returns, the buffer is unchanged.

### Cause
`workGroupNumX` is **workgroups**, not threads.

```cpp
// WRONG: 1024 threads requested as 1024 workgroups
DispatchDesc d = { .workGroupNumX = threadCount };

// RIGHT
DispatchDesc d = { .workGroupNumX = (threadCount + 63) / 64 };   // 64 threads per group
```

---

## 15. Indirect draw failing at submit

### Symptom
`QueueSubmit` fails, or the draw does nothing.

### Cause
The argument buffer was created without `BufferUsageBits::ARGUMENT`.

```cpp
BufferDesc desc = {
    .size  = maxDraws * sizeof(DrawIndexedDesc),
    .usage = BufferUsageBits::ARGUMENT | BufferUsageBits::SHADER_RESOURCE_STORAGE,
};
```

Usage bits are fixed at creation. You cannot add one later.

---

## 16. SPIR-V rejected by the driver

### Symptom
`CreateGraphicsPipeline` returns `FAILURE` with no useful message.

### Cause
SPIR-V version too new. `slangc` and `glslang` default to 1.5 or 1.6; some drivers and backends only
accept up to 1.3.

**Fix:** compile with `-profile spirv_1_3`. This bit Prime-Engine during the Dawn work — the same
lesson applies here.

---

## 17. Reading a texture that was never written

### Symptom
Lighting pass reads black, or reads the previous frame's contents.

### Cause
Missing the attachment → shader-read barrier.

```cpp
TextureBarrierDesc toShaderRead = {
    .texture = gbufferAlbedo,
    .before  = { .access = AccessBits::COLOR_ATTACHMENT_WRITE,
                 .layout = Layout::COLOR_ATTACHMENT,
                 .stages = StageBits::COLOR_ATTACHMENT },
    .after   = { .access = AccessBits::SHADER_RESOURCE,
                 .layout = Layout::SHADER_RESOURCE,
                 .stages = StageBits::FRAGMENT_SHADER },
};
```

This is the heart of a hybrid renderer, and forgetting it is the classic G-Buffer bug.

---

## 18. Live objects at shutdown

### Symptom
Validation reports leaks; sometimes a crash on exit.

### Cause
Something was never destroyed. Use `nriReportLiveObjects(device)` before `nriDestroyDevice` — it
prints what you forgot.

```cpp
nriReportLiveObjects(*device);   // during development, every shutdown
nriDestroyDevice(device);
```

---

## 19. Validation layer off

### Symptom
You are debugging blind.

### Cause
`enableNRIValidation` defaults to `false`.

```cpp
desc.enableNRIValidation = true;
desc.enableGraphicsAPIValidation = true;   // the GAPI's own layer too
```

The validation layer catches missing barriers, wrong layouts, descriptor mismatches — exactly the bugs
that are otherwise invisible until a different driver exposes them. Turn it on from day one, turn it
off only for performance measurement.

---

## 20. The meta-pitfall: silent failure

Notice how many entries above say **"no error is reported"**. That is the defining characteristic of
graphics programming: wrong format, wrong layout, wrong handles, wrong slot — all produce a working
program that draws nothing.

The countermeasure is not careful reading. It is **reading values back**:

- Read pixels back and check the numbers, not just "did it exit 0"
- Print the queried swapchain format and compare it to the pipeline's
- Print `GetTextureDesc` results
- Turn on validation
- Use annotations so profilers show named passes

That is the same discipline Prime-Engine uses everywhere else: prove behaviour by measuring, not by
trusting that a call returned success.

Next: [Quick reference](10-reference.md).
