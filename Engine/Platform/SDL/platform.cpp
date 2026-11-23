#include "platform.h"

#include "../../Core/Log/Engine.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>

SDLApp app;
SDL_GPUTextureFormat gColorFormat = SDL_GPU_TEXTUREFORMAT_INVALID;
SDL_GPUTextureFormat gDepthFormat = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;

// The platform now talks to the GPU seam directly: it owns the window, so it
// owns the swapchain, and it opens the pass in the Dawn path. Including the
// seam header (rather than hand-writing forward declarations) is correct
// because the enums NativeWindowKind and TextureFormat are DEFINED there - a
// forward declaration cannot conjure an enum.
#include "../../Rendering/GPU/GPU.hpp"

GPUBackend primeGPUBackend() {
    // Read ONCE. A per-frame getenv() would let the backend change mid-run,
    // which would mean half the frame went one way and half the other - a
    // spectacular way to fail.
    static GPUBackend chosen = [] {
        const char* v = std::getenv("PRIME_GPU_BACKEND");
        if (v != nullptr && (std::strcmp(v, "dawn") == 0 || std::strcmp(v, "Dawn") == 0)) {
            return GPUBackend::Dawn;
        }
        return GPUBackend::SDL;
    }();
    return chosen;
}

bool init_sdl_gpu() {
    // ---- WINDOW SYSTEM ----
    //
    // Dawn's surface path in this build is X11 ONLY (the Wayland case sits
    // behind DAWN_USE_WAYLAND, which the vcpkg build did not define). So when
    // Dawn is selected, ask SDL for the X11 driver explicitly. On a Wayland
    // session that means going through XWayland, which is present here
    // (DISPLAY=:0).
    //
    // WHY A HINT AND NOT setenv: SDL_SetHint must run BEFORE SDL_Init to take
    // effect, and it is the documented way to pick a driver.
    if (primeGPUBackend() == GPUBackend::Dawn) {
        SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "x11");
    }

    if (!SDL_Init(SDL_INIT_VIDEO)) {
        Prime::log("Platform", nullptr, "SDL_Init Failed: %s", SDL_GetError());
        return false;
    }

    // ---- GPU DEVICE ----
    //
    // In the Dawn path there is NO SDL_GPUDevice: Dawn owns the GPU entirely.
    // Creating one anyway would claim windows for a device nothing draws with.
    if (primeGPUBackend() == GPUBackend::Dawn) {
        Prime::log("Platform", nullptr, "GPU backend: Dawn (WebGPU)");
        return true;
    }

    // Ask only for SPIR-V: that is what slangc emits. Requesting formats we
    // cannot supply would make SDL pick a driver we cannot feed.
    app.gpu = SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_SPIRV, true, nullptr);
    if (app.gpu == nullptr) {
        Prime::log("Platform", nullptr, "SDL_CreateGPUDevice Failed: %s", SDL_GetError());
        return false;
    }

    Prime::log("Platform", nullptr, "GPU Driver: %s", SDL_GetGPUDeviceDriver(app.gpu));
    return true;
}

Window* create_window(const char* title, int width, int height, float r, float g, float b) {
    Window* win = new Window();

    // SDL_WINDOW_RESIZABLE matters: without it the window is fixed-size and
    // the compositor will not let you drag an edge. The old Wayland window was
    // resizable via libdecor, so this keeps parity.
    win->sdlWindow = SDL_CreateWindow(title, width, height, SDL_WINDOW_RESIZABLE);
    if (win->sdlWindow == nullptr) {
        Prime::log("Platform", nullptr, "SDL_CreateWindow Failed: %s", SDL_GetError());
        delete win;
        return nullptr;
    }

    win->width = width;
    win->height = height;
    win->r = r; win->g = g; win->b = b;

    // ---- DAWN PATH: NO SDL_GPU CLAIM ----
    //
    // SDL_ClaimWindowForGPUDevice ties a window to an SDL_GPUDevice. In the Dawn
    // path there is no SDL_GPUDevice at all, so claiming would fail - and if it
    // somehow succeeded, two systems would think they own the window's images.
    //
    // Instead the platform extracts the NATIVE handles SDL already holds and
    // hands them to the seam. The seam's Dawn backend turns them into a surface;
    // no backend type appears here.
    if (primeGPUBackend() == GPUBackend::Dawn) {
        SDL_PropertiesID props = SDL_GetWindowProperties(win->sdlWindow);

        // SDL exposes the X11 Display* directly, which is why this file needs no
        // Xlib include. Including Xlib here would be a war of macros: it
        // #defines None, Success, Bool, Status, Always, True, False as bare
        // tokens, and those collide with Dawn's enum members.
        void* xdisplay = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, nullptr);
        Sint64 xwindow  = SDL_GetNumberProperty(props, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0);

        if (xdisplay == nullptr || xwindow == 0) {
            Prime::log("Platform", nullptr,
                "Dawn needs an X11 window; SDL driver is '%s'",
                SDL_GetCurrentVideoDriver());
            SDL_DestroyWindow(win->sdlWindow);
            delete win;
            return nullptr;
        }

        Prime::GPU::Device* dev = Prime::GPU::createDevice();
        if (dev == nullptr) {
            Prime::log("Platform", nullptr, "Dawn device creation failed");
            SDL_DestroyWindow(win->sdlWindow);
            delete win;
            return nullptr;
        }

        win->gpuSwapchain = Prime::GPU::createSwapchain(
            dev, Prime::GPU::NativeWindowKind::Xlib,
            xdisplay, (void*)(uintptr_t)xwindow);

        if (win->gpuSwapchain == nullptr) {
            Prime::log("Platform", nullptr, "Dawn swapchain creation failed");
            SDL_DestroyWindow(win->sdlWindow);
            delete win;
            return nullptr;
        }

        win->gpuSwapchain->resize((uint32_t)width, (uint32_t)height);

        // Depth texture for the Dawn path. Created through the seam, so the
        // platform never names a backend type.
        win->gpuDepth = Prime::GPU::createTexture(
            dev, (uint32_t)width, (uint32_t)height,
            Prime::GPU::TextureFormat::D32Float, true, false);

        // The pipeline format the engine builds against. Read from the device so
        // a Mesh's pipeline matches the swapchain it draws into.
        gColorFormat = (dev->swapchainFormat() == Prime::GPU::TextureFormat::BGRA8Unorm)
                           ? SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM
                           : SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;

        Prime::log("Platform", nullptr, "Window %dx%d Created (Dawn)", width, height);
        return win;
    }

    // A window must be claimed for the device before it can be drawn into.
    // This is SDL's equivalent of "create an EGL surface for this window".
    if (!SDL_ClaimWindowForGPUDevice(app.gpu, win->sdlWindow)) {
        Prime::log("Platform", nullptr, "Claim Window Failed: %s", SDL_GetError());
        SDL_DestroyWindow(win->sdlWindow);
        delete win;
        return nullptr;
    }

    // The colour format is whatever the swapchain uses. Every pipeline that
    // draws into this window must target the same format, so it is recorded
    // here once and read by Mesh when it builds its pipeline.
    gColorFormat = SDL_GetGPUSwapchainTextureFormat(app.gpu, win->sdlWindow);

    // Depth texture. Without this, overlapping geometry resolves by draw order
    // rather than distance - the same trap as a GL context with no depth
    // attachment.
    SDL_GPUTextureCreateInfo depthInfo = {};
    depthInfo.type = SDL_GPU_TEXTURETYPE_2D;
    depthInfo.format = gDepthFormat;
    depthInfo.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
    depthInfo.width = width;
    depthInfo.height = height;
    depthInfo.layer_count_or_depth = 1;
    depthInfo.num_levels = 1;
    win->depthTexture = SDL_CreateGPUTexture(app.gpu, &depthInfo);
    if (win->depthTexture == nullptr) {
        Prime::log("Platform", nullptr, "Depth Texture Failed: %s", SDL_GetError());
    }

    Prime::log("Platform", nullptr, "Window %dx%d Created", width, height);
    return win;
}

// Rebuild the depth texture at a new size. A depth texture must match the
// colour target exactly, so a resize without this leaves the pass invalid and
// nothing draws.
static void recreate_depth_texture(Window* window) {
    if (window == nullptr || app.gpu == nullptr) return;

    if (window->depthTexture != nullptr) {
        SDL_ReleaseGPUTexture(app.gpu, window->depthTexture);
        window->depthTexture = nullptr;
    }

    SDL_GPUTextureCreateInfo depthInfo = {};
    depthInfo.type = SDL_GPU_TEXTURETYPE_2D;
    depthInfo.format = gDepthFormat;
    depthInfo.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
    depthInfo.width = (Uint32)window->width;
    depthInfo.height = (Uint32)window->height;
    depthInfo.layer_count_or_depth = 1;
    depthInfo.num_levels = 1;
    window->depthTexture = SDL_CreateGPUTexture(app.gpu, &depthInfo);
}

// Opens the COLOUR pass. Called directly when no prepass is used, and by
// end_depth_prepass() when one is.
//
// The depth target here LOADS rather than clears when a prepass has run: the
// depth values from pass 1 are exactly what pass 2 must test against, so
// clearing them would throw away the work.
static void begin_color_pass(Window* window) {
    if (window == nullptr || window->cmd == nullptr || window->swapchain == nullptr) return;

    SDL_GPUColorTargetInfo colorTarget = {};
    colorTarget.texture = window->swapchain;
    colorTarget.clear_color = {window->r, window->g, window->b, 1.0f};
    colorTarget.load_op = SDL_GPU_LOADOP_CLEAR;
    colorTarget.store_op = SDL_GPU_STOREOP_STORE;

    SDL_GPUDepthStencilTargetInfo depthTarget = {};
    depthTarget.texture = window->depthTexture;

    bool hadPrepass = window->depthAlreadyWritten;
    if (hadPrepass) {
        // LOAD, not CLEAR: keep pass 1's depth.
        depthTarget.clear_depth = 1.0f;      // ignored under LOAD
        depthTarget.load_op = SDL_GPU_LOADOP_LOAD;
    } else {
        depthTarget.clear_depth = 1.0f;
        depthTarget.load_op = SDL_GPU_LOADOP_CLEAR;
    }
    depthTarget.store_op = SDL_GPU_STOREOP_STORE;

    // Keep the pass on the Window so a Mesh can find it. A global would break
    // with two windows on screen at once.
    window->renderPass = SDL_BeginGPURenderPass(
        window->cmd, &colorTarget, 1,
        window->depthTexture != nullptr ? &depthTarget : nullptr);
}

void end_depth_prepass(Window* window) {
    if (window == nullptr) return;

    if (window->depthPrepass != nullptr) {
        SDL_EndGPURenderPass(window->depthPrepass);
        window->depthPrepass = nullptr;
    }

    // From here on the depth buffer is filled, so the colour pass must TEST
    // against it but not WRITE it. A mesh reads this flag when building its
    // pipeline state.
    window->depthAlreadyWritten = true;

    begin_color_pass(window);
}

void begin_window_frame(Window* window) {
    if (window == nullptr) return;

    // ---- DAWN PATH ----
    //
    // Dawn has no SDL_GPU command buffer or render pass. Instead the SEAM opens
    // a pass it owns (beginPass), and the platform hands that pass to the
    // rendering layer. There is no prepass split here yet: Dawn records one
    // colour+depth pass, which is correct but leaves the prepass optimisation
    // unused. That is deliberate - one pass proves the path before adding the
    // second.
    if (primeGPUBackend() == GPUBackend::Dawn) {
        Prime::GPU::Device* dev = Prime::GPU::createDevice();
        if (dev == nullptr) return;

        // Resize the swapchain if the window changed size.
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

        // A null colour target means the window is minimised or the swapchain
        // needs reconfiguring. Skipping the frame is correct - drawing into
        // nothing would be a lie.
        if (colour == nullptr) {
            window->gpuOwnedPass = nullptr;
            return;
        }

        window->gpuOwnedPass = Prime::GPU::beginPass(dev, colour, window->gpuDepth);
        return;
    }

    // Keep the depth texture in step with the window size. Checked every frame
    // rather than on a resize event, because the swapchain can change size
    // without SDL_EVENT_WINDOW_RESIZED reaching us (e.g. display scale change).
    if (window->depthTexture == nullptr ||
        window->depthTextureWidth != window->width ||
        window->depthTextureHeight != window->height) {
        recreate_depth_texture(window);
        window->depthTextureWidth = window->width;
        window->depthTextureHeight = window->height;
    }

    window->cmd = SDL_AcquireGPUCommandBuffer(app.gpu);
    if (window->cmd == nullptr) {
        Prime::log("Platform", nullptr, "Acquire Command Buffer Failed: %s", SDL_GetError());
        return;
    }

    // The swapchain texture can be null (e.g. window minimised). That is not
    // an error - it just means this frame has nothing to draw into.
    if (!SDL_AcquireGPUSwapchainTexture(window->cmd, window->sdlWindow,
                                        &window->swapchain, nullptr, nullptr)) {
        Prime::log("Platform", nullptr, "Acquire Swapchain Failed: %s", SDL_GetError());
        window->swapchain = nullptr;
        return;
    }

    // THE FRAME IS NOW TWO PASSES WHEN A PREPASS IS ON.
    //
    // A command buffer can record as many passes as it likes, as long as they
    // do not overlap. So:
    //
    //   pass 1 (here)   depth only  - clears depth, writes the nearest surface
    //   pass 2 (later)  colour      - clears colour, TESTS against that depth
    //
    // Both passes must use the SAME depth texture, and pass 1 must store it -
    // that is the whole mechanism: pass 2 reads what pass 1 wrote.
    if (window->depthPrepassEnabled && window->depthTexture != nullptr) {
        SDL_GPUDepthStencilTargetInfo depthTarget = {};
        depthTarget.texture = window->depthTexture;
        depthTarget.clear_depth = 1.0f;
        depthTarget.load_op = SDL_GPU_LOADOP_CLEAR;
        depthTarget.store_op = SDL_GPU_STOREOP_STORE;

        // ZERO COLOUR TARGETS. SDL accepts a pass with no colour attachment -
        // verified against the real driver, not assumed. Passing nullptr for
        // the array with count 0 is the way to say "depth only".
        window->depthPrepass = SDL_BeginGPURenderPass(
            window->cmd, nullptr, 0, &depthTarget);

        // renderPass stays null for now: children must record into the DEPTH
        // pass first, then the colour pass. end_depth_prepass() swaps them.
        window->renderPass = nullptr;
        return;
    }

    begin_color_pass(window);
}

void end_window_frame(Window* window) {
    if (window == nullptr) return;

    // ---- DAWN PATH ----
    //
    // ORDER IS THE WHOLE POINT HERE: end the pass, THEN present. Presenting
    // while the pass is still open hands the compositor a half-drawn frame.
    if (primeGPUBackend() == GPUBackend::Dawn) {
        if (window->gpuOwnedPass != nullptr) {
            window->gpuOwnedPass->end();      // ends the pass and submits
            Prime::GPU::releasePass(window->gpuOwnedPass);
            window->gpuOwnedPass = nullptr;
        }
        if (window->gpuSwapchain != nullptr) {
            window->gpuSwapchain->present();
        }
        window->depthAlreadyWritten = false;
        return;
    }

    if (window->cmd == nullptr) return;

    if (window->renderPass != nullptr) {
        SDL_EndGPURenderPass(window->renderPass);
        window->renderPass = nullptr;
    }

    // Submit LAST, after every child recorded its draws. Submitting earlier
    // hands the compositor an empty frame - the exact bug that made the
    // triangle invisible under the GL path.
    SDL_SubmitGPUCommandBuffer(window->cmd);
    window->cmd = nullptr;
    window->swapchain = nullptr;

    // Reset for the next frame. If the colour pass never opened (window
    // minimised, or an error mid-frame) the flag must not leak into a frame
    // that has no prepass.
    window->depthAlreadyWritten = false;
    window->depthPrepass = nullptr;
}

// ---- GPU seam accessors ----
//
// Three one-line functions. They exist so the GPU seam never includes
// platform.h's globals, and so a change to how the device is stored is one edit
// instead of a hunt through rendering code.

SDL_GPUDevice* primeSDLGPUDevice() {
    return app.gpu;
}

SDL_GPUTextureFormat primeSDLSwapchainFormat() {
    return gColorFormat;
}

SDL_GPUTextureFormat primeSDLDepthFormat() {
    return gDepthFormat;
}

void destroy_window(Window* window) {
    if (window == nullptr) return;

    // ---- DAWN PATH ----
    //
    // In the Dawn path there is NO SDL_GPUDevice, so every SDL_GPU call below
    // would be handed a null device. That is not merely wrong - it CRASHED at
    // shutdown with "buffer overflow detected", because SDL walked a null
    // device's internal state.
    //
    // Order matters here for the same reason it does in the SDL path: the
    // swapchain and the depth texture must be released while the device is still
    // alive. Releasing a GPU object after its device is gone is a use-after-free.
    if (primeGPUBackend() == GPUBackend::Dawn) {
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
        // outside a frame; nulling it again is harmless and keeps this
        // self-contained.
        window->gpuOwnedPass = nullptr;

        if (window->sdlWindow != nullptr) {
            SDL_DestroyWindow(window->sdlWindow);
            window->sdlWindow = nullptr;
        }
        delete window;
        return;
    }

    if (window->depthTexture != nullptr) {
        SDL_ReleaseGPUTexture(app.gpu, window->depthTexture);
        window->depthTexture = nullptr;
    }
    if (window->sdlWindow != nullptr) {
        SDL_ReleaseWindowFromGPUDevice(app.gpu, window->sdlWindow);
        SDL_DestroyWindow(window->sdlWindow);
        window->sdlWindow = nullptr;
    }
    delete window;
}

void cleanup_sdl() {
    if (app.gpu != nullptr) {
        SDL_WaitForGPUIdle(app.gpu);
        SDL_DestroyGPUDevice(app.gpu);
        app.gpu = nullptr;
    }
    SDL_Quit();
}

