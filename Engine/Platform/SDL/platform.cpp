#include "platform.h"

#include "../../Core/Log/Engine.hpp"

// The platform talks to the GPU seam directly: it owns the window, so it owns
// the swapchain, and it opens the pass. Including the seam header (rather than
// hand-writing forward declarations) is correct because the enums
// NativeWindowKind and TextureFormat are DEFINED there - a forward declaration
// cannot conjure an enum.
#include "../../Rendering/GPU/GPU.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>

bool init_platform() {
    // ---- WINDOW SYSTEM ----
    //
    // LET SDL PICK ITS NATURAL DRIVER. On a Wayland session that is wayland;
    // elsewhere it is x11 or whatever the machine has. create_window() then asks
    // SDL which driver it actually got and extracts the matching native handles,
    // so the engine works on either without a hardcoded choice.
    //
    // THE ESCAPE HATCH: PRIME_VIDEO_DRIVER=x11 forces a specific driver. That
    // matters when Dawn was built WITHOUT the wayland feature - the surface call
    // then fails with "Unsupported sType", and the fix is either a Dawn rebuild
    // or this override. Naming the driver explicitly beats guessing.
    //
    // WHY A HINT AND NOT setenv: SDL_SetHint must run BEFORE SDL_Init to take
    // effect, and it is the documented way to pick a driver.
    if (const char* forced = std::getenv("PRIME_VIDEO_DRIVER")) {
        SDL_SetHint(SDL_HINT_VIDEO_DRIVER, forced);
        Prime::log("Platform", nullptr, "Video driver forced to '%s'", forced);
    }

    if (!SDL_Init(SDL_INIT_VIDEO)) {
        Prime::log("Platform", nullptr, "SDL_Init Failed: %s", SDL_GetError());
        return false;
    }

    // There is no GPU device to create here: Dawn owns the GPU entirely, and
    // createDevice() is called lazily when a window needs a swapchain. Creating
    // an SDL_GPUDevice would claim windows for a device nothing draws with.
    Prime::log("Platform", nullptr, "Window system ready, video driver: %s",
               SDL_GetCurrentVideoDriver());
    return true;
}

Window* create_window(const char* title, int width, int height, float r, float g, float b) {
    Window* win = new Window();

    // SDL_WINDOW_RESIZABLE matters: without it the window is fixed-size and
    // the compositor will not let you drag an edge.
    win->sdlWindow = SDL_CreateWindow(title, width, height, SDL_WINDOW_RESIZABLE);
    if (win->sdlWindow == nullptr) {
        Prime::log("Platform", nullptr, "SDL_CreateWindow Failed: %s", SDL_GetError());
        delete win;
        return nullptr;
    }

    win->width = width;
    win->height = height;
    win->r = r; win->g = g; win->b = b;

    // ---- EXTRACT THE NATIVE HANDLES ----
    //
    // Dawn needs a native window handle to build a surface. The platform reads
    // handles SDL already holds and hands them to the seam; no backend type
    // appears here, and no Xlib or wayland-client include is needed.
    //
    // That last point matters more than it sounds: Xlib #defines None, Success,
    // Bool, Status, Always, True, False, Above, Below as BARE TOKENS, and those
    // collide with Dawn's enum members. Letting SDL supply the pointers sidesteps
    // the whole war of macros.
    SDL_PropertiesID props = SDL_GetWindowProperties(win->sdlWindow);

    // ---- ASK SDL WHICH DRIVER IT ACTUALLY GOT ----
    //
    // Not what we asked for - what we GOT. SDL may fall back (no Wayland
    // compositor, for instance), and extracting the wrong driver's handles
    // produces a surface that fails with "Unsupported sType" rather than
    // anything useful.
    const char* driver = SDL_GetCurrentVideoDriver();

    void* nativeDisplay = nullptr;
    void* nativeSurface = nullptr;
    Prime::GPU::NativeWindowKind kind = Prime::GPU::NativeWindowKind::Xlib;

    if (driver != nullptr && std::strcmp(driver, "wayland") == 0) {
        // Wayland: a wl_display* and a wl_surface*. Dawn's Wayland surface
        // source takes both directly.
        nativeDisplay = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER, nullptr);
        nativeSurface = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER, nullptr);
        kind = Prime::GPU::NativeWindowKind::Wayland;
    } else {
        // X11 / XWayland: a Display* and an integer window id, which the seam
        // takes as an opaque pointer.
        nativeDisplay = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, nullptr);
        Sint64 xwindow = SDL_GetNumberProperty(props, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0);
        if (xwindow != 0) nativeSurface = (void*)(uintptr_t)xwindow;
        kind = Prime::GPU::NativeWindowKind::Xlib;
    }

    if (nativeDisplay == nullptr || nativeSurface == nullptr) {
        Prime::log("Platform", nullptr,
            "Could not get native handles from SDL driver '%s'",
            driver != nullptr ? driver : "(none)");
        SDL_DestroyWindow(win->sdlWindow);
        delete win;
        return nullptr;
    }

    Prime::GPU::Device* dev = Prime::GPU::createDevice();
    if (dev == nullptr) {
        Prime::log("Platform", nullptr, "Device creation failed");
        SDL_DestroyWindow(win->sdlWindow);
        delete win;
        return nullptr;
    }

    Prime::log("Platform", nullptr, "Surface from '%s' (%s)",
               driver != nullptr ? driver : "(none)",
               kind == Prime::GPU::NativeWindowKind::Wayland ? "wayland" : "xlib");

    win->gpuSwapchain = Prime::GPU::createSwapchain(dev, kind, nativeDisplay, nativeSurface);
    if (win->gpuSwapchain == nullptr) {
        Prime::log("Platform", nullptr, "Swapchain creation failed");
        SDL_DestroyWindow(win->sdlWindow);
        delete win;
        return nullptr;
    }

    win->gpuSwapchain->resize((uint32_t)width, (uint32_t)height);

    // Depth texture. Without one, overlapping geometry resolves by draw order
    // instead of by distance - the same trap as a GL context with no depth
    // attachment.
    win->gpuDepth = Prime::GPU::createTexture(
        dev, (uint32_t)width, (uint32_t)height,
        Prime::GPU::TextureFormat::D32Float, true, false);

    win->depthTextureWidth = width;
    win->depthTextureHeight = height;

    Prime::log("Platform", nullptr, "Window %dx%d Created", width, height);
    return win;
}

void begin_window_frame(Window* window) {
    if (window == nullptr) return;

    Prime::GPU::Device* dev = Prime::GPU::createDevice();
    if (dev == nullptr) return;

    // ---- RESIZE ----
    //
    // Checked every frame rather than on a resize event, because the swapchain
    // can change size without SDL_EVENT_WINDOW_RESIZED reaching us (e.g. a
    // display scale change). A depth texture must match the colour target
    // exactly, so a resize without this leaves the pass invalid.
    if (window->gpuSwapchain != nullptr &&
        (window->gpuDepth == nullptr ||
         window->depthTextureWidth != window->width ||
         window->depthTextureHeight != window->height)) {

        window->gpuSwapchain->resize((uint32_t)window->width, (uint32_t)window->height);

        if (window->gpuDepth != nullptr) {
            Prime::GPU::destroyTexture(dev, window->gpuDepth);
        }
        window->gpuDepth = Prime::GPU::createTexture(
            dev, (uint32_t)window->width, (uint32_t)window->height,
            Prime::GPU::TextureFormat::D32Float, true, false);

        window->depthTextureWidth = window->width;
        window->depthTextureHeight = window->height;
    }

    Prime::GPU::Texture* colour = nullptr;
    if (window->gpuSwapchain != nullptr) {
        colour = window->gpuSwapchain->currentTexture();
    }

    // A null colour target means the window is minimised or the swapchain needs
    // reconfiguring. Skipping the frame is correct - drawing into nothing would
    // be a lie.
    if (colour == nullptr) {
        window->gpuOwnedPass = nullptr;
        return;
    }

    window->gpuOwnedPass = Prime::GPU::beginPass(dev, colour, window->gpuDepth);

    // ONE PASS, COLOUR + DEPTH.
    //
    // A prepass is an optimisation, not a correctness requirement, so the
    // picture is right without it. The flag says "this frame handles depth as it
    // draws", which is what makes a mesh bind its colour pipeline.
    window->depthAlreadyWritten = true;
}

void end_window_frame(Window* window) {
    if (window == nullptr) return;

    // ORDER IS THE WHOLE POINT HERE: end the pass, THEN present. Presenting
    // while the pass is still open hands the compositor a half-drawn frame.
    if (window->gpuOwnedPass != nullptr) {
        window->gpuOwnedPass->end();      // ends the pass and submits
        Prime::GPU::releasePass(window->gpuOwnedPass);
        window->gpuOwnedPass = nullptr;
    }
    if (window->gpuSwapchain != nullptr) {
        window->gpuSwapchain->present();
    }

    window->depthAlreadyWritten = false;
}

void destroy_window(Window* window) {
    if (window == nullptr) return;

    // ORDER MATTERS: the swapchain and the depth texture must be released while
    // the device is still alive. Releasing a GPU object after its device is gone
    // is a use-after-free.
    Prime::GPU::Device* dev = Prime::GPU::createDevice();
    if (dev != nullptr) {
        if (window->gpuDepth != nullptr) {
            Prime::GPU::destroyTexture(dev, window->gpuDepth);
            window->gpuDepth = nullptr;
        }
        if (window->gpuSwapchain != nullptr) {
            Prime::GPU::destroySwapchain(window->gpuSwapchain);
            window->gpuSwapchain = nullptr;
        }
    }

    // The pass wrapper is owned by the frame functions and is already null
    // outside a frame; nulling it again is harmless.
    window->gpuOwnedPass = nullptr;

    if (window->sdlWindow != nullptr) {
        SDL_DestroyWindow(window->sdlWindow);
        window->sdlWindow = nullptr;
    }
    delete window;
}

void cleanup_platform() {
    SDL_Quit();
}
