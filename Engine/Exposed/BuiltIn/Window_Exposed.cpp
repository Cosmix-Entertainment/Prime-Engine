
#include "Window_Exposed.hpp"

#include "Camera/Camera.hpp"

// The event type this window emits. Declared here at namespace scope - open
// registration means any file can declare its own types with no central list.
// The matching `extern` declaration lives in Window_Exposed.h, so every module
// that includes it shares this same EventType object (and therefore the same
// registry id).
//
// WindowResizedPayload is defined in the header too - do not redefine it here.
const EventType kWindowResized = {"WindowResized"};

TLWindow::TLWindow() {
    Exposed::SetName("Window");
    WindowRegistry::howManyWindowsAreOnScreen += 1;
    TriggerCall("Registered to WindowRegistry");
    newWin = create_window("sup brotha", 500, 500, 0.0f, 0.3f, 0.4f);
};

TLWindow::~TLWindow() {
    WindowRegistry::howManyWindowsAreOnScreen -= 1;
    TriggerCall("Unregitered from WindowRegistry");
    destroy_window(newWin);
};

Window* TLWindow::window() const {
    return newWin;
}

void TLWindow::setCamera(Camera* cam) {
    camera = cam;
    TriggerCall(cam != nullptr ? "Camera Attached" : "Camera Detached");
}

Camera* TLWindow::getCamera() const {
    return camera;
}

void TLWindow::update() {
    // SDL delivers events through a queue; nothing happens unless it is pumped.
    // Without this the window cannot be closed and resize never fires.
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
        if (event.type == SDL_EVENT_QUIT) {
            newWin->should_close = true;
        }
        if (event.type == SDL_EVENT_WINDOW_RESIZED) {
            newWin->width = event.window.data1;
            newWin->height = event.window.data2;
        }
    }

    if (newWin->should_close) {
        // requestDeletion() rather than setting the flag directly: it also
        // marks ancestors so the sweep finds this window.
        requestDeletion();
        return;
    }

    // Simulation only. update() reports state changes; draw() renders. They
    // are separate so that an event emitted here is delivered by the NEXT
    // dispatch - which happens before the next draw - giving listeners a whole
    // frame to react before the change is ever rendered.
    //
    // Doing both in update() caused a visible one-frame lag: the window
    // emitted WindowResized after dispatch had already run, so the camera
    // recomputed its projection only after the frame had been drawn.
    if (newWin->width != lastWidth || newWin->height != lastHeight) {
        lastWidth = newWin->width;
        lastHeight = newWin->height;

        WindowResizedPayload payload;
        payload.width = newWin->width;
        payload.height = newWin->height;

        // emitWith copies the payload into the per-frame arena, so this stack
        // local is safe to use even though dispatch happens after we return.
        emitWith(kWindowResized, payload);
    }
}

void TLWindow::beginFrame(FrameContext* ctx) {
    if (newWin->should_close) return;

    // Acquire a command buffer and open a render pass clearing colour+depth.
    // Children record into that pass; endFrame() closes and submits it.
    begin_window_frame(newWin);

    // Hand the frame down to the children. Without these two handles a mesh
    // has nothing to record into and draws nothing.
    if (ctx != nullptr) {
        ctx->commandBuffer = newWin->cmd;
        ctx->renderPass = newWin->renderPass;
    }
}

void TLWindow::draw(FrameContext* ctx) {
    // A window does not draw itself; it hosts its children. The base class
    // walks them right after this returns.
    (void)ctx;
}

FrameContext TLWindow::childFrameContext(FrameContext* ignored) {
    (void)ignored;

    // Start from the incoming context so the GPU handles (command buffer and
    // render pass, set by beginFrame) survive the hand-off. Building a fresh
    // FrameContext here was a real bug: it silently dropped both handles, so
    // every child saw nullptr and drew nothing while the log still said the
    // pipeline had built successfully.
    FrameContext out;
    if (ignored != nullptr) {
        out = *ignored;
    }

    // A window is the source of the viewpoint for everything inside it. It
    // ignores whatever came in from above (the root passes nullptr) and hands
    // its own camera to its children instead.
    //
    // With no camera there is no projection to offer, so children get
    // viewProjection == nullptr and anything that needs a matrix (a mesh)
    // draws nothing. That is honest: an identity fallback would put geometry
    // at raw clip-space coordinates, which looks like a rendering bug rather
    // than a missing camera.
    if (camera != nullptr) {
        out.viewProjection = &camera->matrix();
    } else {
        out.viewProjection = nullptr;
    }
    return out;
}

void TLWindow::endFrame(FrameContext* ctx) {
    (void)ctx;
    if (newWin->should_close) return;

    // Close the pass and submit LAST, after every child recorded its draws.
    // Submitting earlier hands the compositor an empty frame - the bug that
    // made the triangle invisible under the GL path. That is exactly why this
    // is a separate hook from draw().
    end_window_frame(newWin);
}


int TLWindow::debugCountDrawnPixels() {
    if (newWin == nullptr || app.gpu == nullptr) return -1;

    const int W = newWin->width, H = newWin->height;

    // Offscreen colour target: the swapchain texture cannot be downloaded, so
    // proof requires rendering into a texture we own.
    SDL_GPUTextureCreateInfo colorInfo = {};
    colorInfo.type = SDL_GPU_TEXTURETYPE_2D;
    colorInfo.format = gColorFormat;
    colorInfo.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
    colorInfo.width = W;
    colorInfo.height = H;
    colorInfo.layer_count_or_depth = 1;
    colorInfo.num_levels = 1;
    SDL_GPUTexture* offscreen = SDL_CreateGPUTexture(app.gpu, &colorInfo);
    if (offscreen == nullptr) return -1;

    SDL_GPUTextureCreateInfo depthInfo = {};
    depthInfo.type = SDL_GPU_TEXTURETYPE_2D;
    depthInfo.format = gDepthFormat;
    depthInfo.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
    depthInfo.width = W;
    depthInfo.height = H;
    depthInfo.layer_count_or_depth = 1;
    depthInfo.num_levels = 1;
    SDL_GPUTexture* depth = SDL_CreateGPUTexture(app.gpu, &depthInfo);

    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(app.gpu);

    SDL_GPUColorTargetInfo colorTarget = {};
    colorTarget.texture = offscreen;
    colorTarget.clear_color = {newWin->r, newWin->g, newWin->b, 1.0f};
    colorTarget.load_op = SDL_GPU_LOADOP_CLEAR;
    colorTarget.store_op = SDL_GPU_STOREOP_STORE;

    SDL_GPUDepthStencilTargetInfo depthTarget = {};
    depthTarget.texture = depth;
    depthTarget.clear_depth = 1.0f;
    depthTarget.load_op = SDL_GPU_LOADOP_CLEAR;
    depthTarget.store_op = SDL_GPU_STOREOP_STORE;

    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &colorTarget, 1,
                                                     depth != nullptr ? &depthTarget : nullptr);

    // Draw the children into this pass, going through the SAME hand-off the
    // real frame uses: beginFrame sets the GPU handles, then childFrameContext
    // decides what the children see.
    //
    // This is deliberately not a hand-built FrameContext. An earlier version of
    // this helper constructed one directly and set the handles itself, which
    // meant it never exercised childFrameContext - and childFrameContext was
    // dropping both handles, so the real engine drew nothing while this test
    // reported thousands of pixels. A test that bypasses the production path
    // proves nothing about the production path.
    FrameContext ctx;
    ctx.commandBuffer = cmd;
    ctx.renderPass = pass;
    ctx = childFrameContext(&ctx);

    for (size_t i = 0; i < childCount(); ++i) {
        VisualInstance3D* visual =
            dynamic_cast<VisualInstance3D*>(getChildren()[i].get());
        if (visual != nullptr) visual->drawTree(&ctx);
    }

    SDL_EndGPURenderPass(pass);

    Uint32 bytes = (Uint32)(W * H * 4);
    SDL_GPUTransferBufferCreateInfo tb = {};
    tb.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
    tb.size = bytes;
    SDL_GPUTransferBuffer* readback = SDL_CreateGPUTransferBuffer(app.gpu, &tb);

    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    SDL_GPUTextureRegion region = {};
    region.texture = offscreen;
    region.w = (Uint32)W; region.h = (Uint32)H; region.d = 1;
    SDL_GPUTextureTransferInfo dst = {};
    dst.transfer_buffer = readback;
    dst.offset = 0;
    SDL_DownloadFromGPUTexture(copy, &region, &dst);
    SDL_EndGPUCopyPass(copy);

    SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
    SDL_WaitForGPUFences(app.gpu, true, &fence, 1);
    SDL_ReleaseGPUFence(app.gpu, fence);

    Uint8* pixels = (Uint8*)SDL_MapGPUTransferBuffer(app.gpu, readback, false);
    // Vulkan swapchain format is BGRA: bytes are B,G,R,A. Clear colour
    // (0, 0.3, 0.4) arrives as B=102 G=76 R=0.
    int lit = 0;
    for (int i = 0; i < W * H; i++) {
        Uint8 b = pixels[i*4+0], g = pixels[i*4+1], r = pixels[i*4+2];
        if (!(r == 0 && g == 76 && b == 102)) lit++;
    }
    SDL_UnmapGPUTransferBuffer(app.gpu, readback);
    SDL_ReleaseGPUTransferBuffer(app.gpu, readback);
    SDL_ReleaseGPUTexture(app.gpu, offscreen);
    if (depth != nullptr) SDL_ReleaseGPUTexture(app.gpu, depth);
    return lit;
}

int TLWindow::debugCountDistinctBrightness() {
    if (newWin == nullptr || app.gpu == nullptr) return -1;

    const int W = newWin->width, H = newWin->height;

    // Same offscreen setup as debugCountDrawnPixels - a swapchain texture
    // cannot be downloaded, so proof needs a texture we own.
    SDL_GPUTextureCreateInfo colorInfo = {};
    colorInfo.type = SDL_GPU_TEXTURETYPE_2D;
    colorInfo.format = gColorFormat;
    colorInfo.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
    colorInfo.width = W; colorInfo.height = H;
    colorInfo.layer_count_or_depth = 1; colorInfo.num_levels = 1;
    SDL_GPUTexture* offscreen = SDL_CreateGPUTexture(app.gpu, &colorInfo);
    if (offscreen == nullptr) return -1;

    SDL_GPUTextureCreateInfo depthInfo = {};
    depthInfo.type = SDL_GPU_TEXTURETYPE_2D;
    depthInfo.format = gDepthFormat;
    depthInfo.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
    depthInfo.width = W; depthInfo.height = H;
    depthInfo.layer_count_or_depth = 1; depthInfo.num_levels = 1;
    SDL_GPUTexture* depth = SDL_CreateGPUTexture(app.gpu, &depthInfo);

    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(app.gpu);

    SDL_GPUColorTargetInfo colorTarget = {};
    colorTarget.texture = offscreen;
    colorTarget.clear_color = {newWin->r, newWin->g, newWin->b, 1.0f};
    colorTarget.load_op = SDL_GPU_LOADOP_CLEAR;
    colorTarget.store_op = SDL_GPU_STOREOP_STORE;

    SDL_GPUDepthStencilTargetInfo depthTarget = {};
    depthTarget.texture = depth;
    depthTarget.clear_depth = 1.0f;
    depthTarget.load_op = SDL_GPU_LOADOP_CLEAR;
    depthTarget.store_op = SDL_GPU_STOREOP_STORE;

    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &colorTarget, 1,
                                                     depth != nullptr ? &depthTarget : nullptr);

    FrameContext ctx;
    ctx.commandBuffer = cmd;
    ctx.renderPass = pass;
    ctx = childFrameContext(&ctx);

    for (size_t i = 0; i < childCount(); ++i) {
        VisualInstance3D* visual = dynamic_cast<VisualInstance3D*>(getChildren()[i].get());
        if (visual != nullptr) visual->drawTree(&ctx);
    }
    SDL_EndGPURenderPass(pass);

    Uint32 bytes = (Uint32)(W * H * 4);
    SDL_GPUTransferBufferCreateInfo tb = {};
    tb.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
    tb.size = bytes;
    SDL_GPUTransferBuffer* readback = SDL_CreateGPUTransferBuffer(app.gpu, &tb);

    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    SDL_GPUTextureRegion region = {};
    region.texture = offscreen;
    region.w = (Uint32)W; region.h = (Uint32)H; region.d = 1;
    SDL_GPUTextureTransferInfo dst = {};
    dst.transfer_buffer = readback; dst.offset = 0;
    SDL_DownloadFromGPUTexture(copy, &region, &dst);
    SDL_EndGPUCopyPass(copy);

    SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
    SDL_WaitForGPUFences(app.gpu, true, &fence, 1);
    SDL_ReleaseGPUFence(app.gpu, fence);

    Uint8* pixels = (Uint8*)SDL_MapGPUTransferBuffer(app.gpu, readback, false);

    // Histogram the green channel of every non-background pixel. Green is the
    // channel least affected by the slightly blue tint in the shader colour.
    bool seen[256] = {false};
    int distinct = 0;
    for (int i = 0; i < W * H; i++) {
        Uint8 b = pixels[i*4+0], g = pixels[i*4+1], r = pixels[i*4+2];
        // Skip the exact clear colour (BGRA of 0, 0.3, 0.4).
        if (r == 0 && g == 76 && b == 102) continue;
        if (!seen[g]) { seen[g] = true; ++distinct; }
    }

    SDL_UnmapGPUTransferBuffer(app.gpu, readback);
    SDL_ReleaseGPUTransferBuffer(app.gpu, readback);
    SDL_ReleaseGPUTexture(app.gpu, offscreen);
    if (depth != nullptr) SDL_ReleaseGPUTexture(app.gpu, depth);
    return distinct;
}
