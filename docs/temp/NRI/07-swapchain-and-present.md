# Swapchain and presentation

This is how your rendered image reaches the screen. It is the most platform-specific part of NRI,
because it is the one place that must talk to the window system.

---

## 1. What a swapchain is

A swapchain is an array of images the compositor shows in rotation. You render into one, present it,
and get a different one next frame. The OS decides when to actually display it.

```
   frame N      render into image[0] ──present──►  displayed
   frame N+1    render into image[1] ──present──►  displayed
   frame N+2    render into image[0] ──present──►  displayed  (image[0] was released)
```

Two images is the minimum for smooth presentation; three gives the driver more room. NRI lets you
ask for a count and tells you what you got.

---

## 2. Giving NRI your window

NRI does not create windows. You create one (SDL, GLFW, Win32, XCB, whatever) and hand over the
native handles.

```cpp
NriStruct(Window) {
    // Only one entity must be initialized
    Nri(WindowsWindow) windows;
    Nri(X11Window) x11;
    Nri(WaylandWindow) wayland;
    Nri(MetalWindow) metal;
    Nri(AndroidWindow) android;
};
```

### Wayland (Linux, native)

```cpp
NriStruct(WaylandWindow) {
    void* display;      // wl_display
    void* surface;      // wl_surface
};
```

### X11 / XWayland

```cpp
NriStruct(X11Window) {
    void* dpy;          // Display
    uint64_t window;    // Window
};
```

### Windows

```cpp
NriStruct(WindowsWindow) {
    // HWND - expects the WIN32 platform macro
};
```

> **Note:** The X11 and Wayland paths are compiled in only if `NRI_ENABLE_XLIB_SUPPORT` /
> `NRI_ENABLE_WAYLAND_SUPPORT` were defined. Asking for a swapchain on a build without the matching
> support returns `FAILURE`.

### Getting the handles from SDL

SDL 3 exposes exactly what NRI wants:

```cpp
SDL_PropertiesID props = SDL_GetWindowProperties(window);

// Wayland
void* wlDisplay = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER, nullptr);
void* wlSurface = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER, nullptr);

// X11
void* x11Display = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, nullptr);
uint64_t x11Window = SDL_GetNumberProperty(props, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0);
```

Ask SDL which driver it actually picked, rather than assuming:

```cpp
const char* driver = SDL_GetCurrentVideoDriver();   // "wayland" or "x11"

Window nriWindow = {};
if (strcmp(driver, "wayland") == 0) {
    nriWindow.wayland.display = wlDisplay;
    nriWindow.wayland.surface = wlSurface;
} else {
    nriWindow.x11.dpy = x11Display;
    nriWindow.x11.window = x11Window;
}
```

That branch matters: on a Wayland desktop with XWayland available, SDL may pick either, and passing
the wrong handles produces a window that never appears.

---

## 3. Creating the swapchain

```cpp
NriStruct(SwapChainDesc) {
    Nri(Window) window;
    const NriPtr(Queue) queue;          // GRAPHICS (or COMPUTE if features.presentFromCompute)

    Nri(Dim_t) width;
    Nri(Dim_t) height;
    uint8_t textureNum;                 // desired; query the real count afterwards
    Nri(SwapChainFormat) format;        // desired; query the real format afterwards

    Nri(SwapChainBits) flags;
    NriOptional uint8_t queuedFrameNum; // max frame latency / frames in flight

    NriOptional Nri(Scaling) scaling;   // ONE_TO_ONE or STRETCH
    NriOptional Nri(Gravity) gravityX;
    NriOptional Nri(Gravity) gravityY;

    NriOptional const NriPtr(HdrMetadata) hdrMetadata;   // VK only, needs VK_EXT_hdr_metadata
};
```

```cpp
SwapChainDesc desc = {};
desc.window     = nriWindow;
desc.queue      = graphicsQueue;
desc.width      = windowWidth;
desc.height     = windowHeight;
desc.textureNum = 3;
desc.format     = SwapChainFormat::BT709_G22_8BIT;   // standard SDR 8-bit

SwapChain* swapChain = nullptr;
NRI_CHECK(swapInterface.CreateSwapChain(*device, desc, swapChain));
```

### Swapchain formats

```cpp
NriEnum(SwapChainFormat, uint8_t,
    BT709_G10_16BIT,        // 10-bit, HDR-ish
    BT709_G22_8BIT,         // standard SDR 8-bit - start here
    BT709_G22_10BIT,        // 10-bit SDR
    BT2020_G2084_10BIT      // HDR10
);
```

> **Warning:** `desc.format` is a *desire*, not a guarantee. The actual format must be queried from
> one of the swapchain textures after creation — see the next section.

### Querying what you actually got

```cpp
uint32_t textureNum = 0;
Texture* const* textures = swapInterface.GetSwapChainTextures(*swapChain, textureNum);

// The real format:
TextureDesc textureDesc = core.GetTextureDesc(*textures[0]);
Format actualFormat = textureDesc.format;
```

**Use `actualFormat`** in your pipeline's `ColorAttachmentDesc::format`. If you hardcode
`BGRA8_UNORM` and the driver gives you `RGBA8_UNORM`, you render nothing and get no error — this is
one of the most common "why is my screen black" bugs.

### Resizing

On resize you must recreate the swapchain:

```cpp
swapInterface.DestroySwapChain(swapChain);
// update width/height
NRI_CHECK(swapInterface.CreateSwapChain(*device, desc, swapChain));
```

Two results you will see during resize, and neither is a bug:

| Result | Meaning | What to do |
|---|---|---|
| `NOT_READY` | VK: surface has zero extent | Skip the frame, pump events, retry |
| `OUT_OF_DATE` | Swapchain needs recreating | Destroy, recreate, retry |

> **Tip:** If `features.resizableSwapChain` is not supported, resizing triggers `OUT_OF_DATE` on
> present rather than scaling. Check the feature before assuming scaling works.

---

## 4. The frame loop

This is the complete acquire → render → present cycle.

```cpp
// Per frame.
uint32_t textureIndex = 0;

Result acquire = swapInterface.AcquireNextTexture(*swapChain, *acquireSemaphore, textureIndex);
if (acquire == Result::NOT_READY) {
    // Window is minimised or zero-sized - skip this frame.
    return;
}
NRI_CHECK(acquire);

Texture* backBuffer = textures[textureIndex];

// ... record commands, ending with the barrier to Layout::PRESENT ...

NRI_CHECK(core.EndCommandBuffer(*cmdBuffer));

// Submit, waiting for the image to be available.
FenceSubmitDesc waitAcquire = {
    .fence  = acquireSemaphore,
    .value  = 0,               // binary semaphore: value is ignored
    .stages = StageBits::COLOR_ATTACHMENT,
};

FenceSubmitDesc signalRenderDone = {
    .fence  = renderFence,
    .value  = frameValue,
    .stages = StageBits::ALL,
};

QueueSubmitDesc submit = {};
submit.waitFences       = &waitAcquire;
submit.waitFenceNum     = 1;
submit.commandBuffers   = &cmdBuffer;
submit.commandBufferNum = 1;
submit.signalFences     = &signalRenderDone;
submit.signalFenceNum   = 1;

NRI_CHECK(core.QueueSubmit(*graphicsQueue, submit));

// Present.
uint64_t presentId = frameValue;
NRI_CHECK(swapInterface.QueuePresent(*swapChain, *releaseSemaphore, presentId));
```

### The two semaphores

| Semaphore | Wait or signal | Purpose |
|---|---|---|
| `acquireSemaphore` | GPU **waits** on it | "don't render until this image is free" |
| `releaseSemaphore` | GPU **signals** it | "this image is ready to display" |

They are binary semaphores, not timeline fences — that is why `FenceSubmitDesc::value` is ignored for
them.

### Waiting for present (optional)

```cpp
swapInterface.WaitForPresent(*swapChain, presentId);
```

Blocks until that present has actually been displayed. Rarely needed; useful for frame pacing
experiments and for `NRILowLatency`.

---

## 5. Display information

```cpp
NriStruct(DisplayDesc) {
    Nri(ChromaticityCoords) redPrimary;
    Nri(ChromaticityCoords) greenPrimary;
    Nri(ChromaticityCoords) bluePrimary;
    Nri(ChromaticityCoords) whitePoint;
    float minLuminance;
    float maxLuminance;
    float maxFullFrameLuminance;
    float sdrLuminance;
    bool isHDR;
};
```

```cpp
DisplayDesc display = {};
NRI_CHECK(swapInterface.GetDisplayDesc(*swapChain, display));
if (display.isHDR) { /* consider an HDR swapchain format */ }
```

---

## 6. Presentation flags and scaling

```cpp
Nri(SwapChainBits) flags;      // see NRISwapChain.h for the bit list

NriEnum(Scaling, uint8_t,
    ONE_TO_ONE,     // no scaling, 1:1 pixel mapping
    STRETCH         // minified or magnified stretching
);

NriEnum(Gravity, uint8_t,
    MIN,            // gravitate towards top or left (Windows style)
    ...
);
```

`queuedFrameNum` is worth setting — it caps how many frames the GPU may queue ahead, which bounds
input latency:

```cpp
desc.queuedFrameNum = 2;    // "max frame latency"
```

> **Note:** `queuedFrameNum` mostly matters for D3D11. On Vulkan the swapchain's image count is the
> limiter.

---

## 7. Cleanup order

Swapchain teardown has a strict order, and getting it wrong produces a crash at exit — often after
everything looked fine:

```cpp
// 1. Make sure the GPU is done with the swapchain images.
core.DeviceWaitIdle(*device);

// 2. Destroy the swapchain BEFORE the device.
swapInterface.DestroySwapChain(swapChain);

// 3. Then destroy everything else, then the device.
nriDestroyDevice(device);
```

> **Warning:** A GPU device must be released before the window system it draws into. Destroying the
> window first, then the device, leaves the driver presenting to freed memory. That is a
> `*** buffer overflow detected ***` or a segfault at exit, and it is the single most common
> teardown bug in this kind of renderer.

---

## 8. What Prime-Engine needs from this page

| Engine concept | NRI shape |
|---|---|
| SDL window | `SDL_GetWindowProperties` → `Window` struct |
| Driver-aware branch | `SDL_GetCurrentVideoDriver()` → wayland vs x11 |
| Backbuffer | `GetSwapChainTextures` → pick by `textureIndex` |
| Clear colour | `AttachmentDesc::clearValue` on the backbuffer attachment |
| Resize | destroy + recreate swapchain, handle `NOT_READY` |

The driver-aware branch is the important one. Prime-Engine already learned this lesson with its SDL
platform layer: on a Wayland desktop SDL may hand you either Wayland or X11 pointers, and using the
wrong ones gives a window that never appears — with no error to explain it.

Next: [Extensions](08-extensions.md).
