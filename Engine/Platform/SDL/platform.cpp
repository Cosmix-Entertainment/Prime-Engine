#include "platform.h"

#include "../../Core/Log/Engine.hpp"

#include <cstdio>

SDLApp app;
SDL_GPUTextureFormat gColorFormat = SDL_GPU_TEXTUREFORMAT_INVALID;
SDL_GPUTextureFormat gDepthFormat = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;

bool init_sdl_gpu() {
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        Prime::log("Platform", nullptr, "SDL_Init Failed: %s", SDL_GetError());
        return false;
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

    // A window must be claimed for the device before it can be drawn into.
    // This is SDL's equivalent of "create an EGL surface for this window".
    if (!SDL_ClaimWindowForGPUDevice(app.gpu, win->sdlWindow)) {
        Prime::log("Platform", nullptr, "Claim Window Failed: %s", SDL_GetError());
        SDL_DestroyWindow(win->sdlWindow);
        delete win;
        return nullptr;
    }

    win->width = width;
    win->height = height;
    win->r = r; win->g = g; win->b = b;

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

void begin_window_frame(Window* window) {
    if (window == nullptr) return;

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

    // The pass is opened here and closed in end_window_frame(). Everything the
    // children record in between lands in this one pass, which is what a
    // command buffer wants.
    SDL_GPUColorTargetInfo colorTarget = {};
    colorTarget.texture = window->swapchain;
    colorTarget.clear_color = {window->r, window->g, window->b, 1.0f};
    colorTarget.load_op = SDL_GPU_LOADOP_CLEAR;
    colorTarget.store_op = SDL_GPU_STOREOP_STORE;

    SDL_GPUDepthStencilTargetInfo depthTarget = {};
    depthTarget.texture = window->depthTexture;
    depthTarget.clear_depth = 1.0f;
    depthTarget.load_op = SDL_GPU_LOADOP_CLEAR;
    depthTarget.store_op = SDL_GPU_STOREOP_STORE;

    // Keep the pass on the Window so a Mesh can find it. A global would break
    // with two windows on screen at once.
    window->renderPass = SDL_BeginGPURenderPass(
        window->cmd, &colorTarget, 1,
        window->depthTexture != nullptr ? &depthTarget : nullptr);
}

void end_window_frame(Window* window) {
    if (window == nullptr || window->cmd == nullptr) return;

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
}

void destroy_window(Window* window) {
    if (window == nullptr) return;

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

