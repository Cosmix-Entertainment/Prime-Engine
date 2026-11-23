
#pragma once

// ===========================================================================
// Engine/Platform/SDL/platform.h - the SDL3 GPU platform layer
// ===========================================================================
//
// This replaces Engine/Platform/Linux/platform.{h,cpp} (Wayland + libdecor +
// EGL + OpenGL). Same function names on purpose, so the node layer
// (Window_Exposed.cpp) needs almost no change: the swap is in the platform,
// not in the object model.
//
// WHY SDL3 GPU AND NOT DAWN
// -------------------------
// Both are cross-platform GPU abstractions (Vulkan / D3D12 / Metal). The
// difference that decides it here:
//   * SDL_GPU consumes SPIR-V, which `slangc` already emits. The shader
//     pipeline survives with only a target change.
//   * Dawn consumes WGSL, which would force a shader-language migration.
//   * SDL3 also supplies the window, so it is ONE dependency instead of two.
// Verified on this machine before any of this was written:
// Tests/SDLProof/ renders the triangle and reads back 31250 pixels.
//
// WHY A COMMAND BUFFER, NOT IMMEDIATE MODE
// ----------------------------------------
// GL was immediate-mode: make context current, draw each call, swap. SDL_GPU
// is a scope: acquire ONE command buffer, record the whole frame into it
// (begin pass, draw everything, end pass), submit once. So the old
// render_window()/present_window() pair becomes:
//
//     begin_window_frame(win)   acquire command buffer, open the render pass
//     ...children record draws into the pass...
//     end_window_frame(win)     end the pass, submit, release
//
// which is exactly the beginFrame/draw/endFrame shape VisualInstance3D already
// has.

#include <SDL3/SDL.h>
#include <cstdint>

// The window's clear colour, kept on the Window so a node can read it.
struct Window;

// Forward declarations of the GPU seam's objects. The platform layer owns
// WINDOWING and therefore owns the swapchain - but it holds seam pointers, not
// backend types, so this header stays free of Dawn and SDL_GPU specifics.
namespace Prime::GPU { class Swapchain; class Texture; class Pass; class Device; }

// Which GPU backend to render through.
//
// WHY THIS LIVES IN THE PLATFORM LAYER: the backend choice affects how the
// window is created (Dawn needs native handles; SDL_GPU claims the window for
// its own device). So the decision has to be made before either happens.
enum class GPUBackend {
    SDL,    // SDL_GPU, the original path
    Dawn,   // WebGPU via Dawn
};

// The backend selected for this run, from PRIME_GPU_BACKEND=dawn|sdl.
// Defaults to SDL, so an unset environment behaves exactly as before.
GPUBackend primeGPUBackend();

// Everything shared by all windows: the GPU device and a couple of globals.
//
// SDL_GPUDevice is the analogue of the EGL display+context pair. There is one
// per process; windows are "claimed" for it rather than each owning a context.
struct SDLApp {
    SDL_GPUDevice* gpu = nullptr;
    bool running = false;
};

extern SDLApp app;

// The colour and depth formats every pipeline must match. Exposed as globals
// because a Mesh builds its pipeline from them and the window owns the
// swapchain - they have to agree, and hardcoding both invites drift.
extern SDL_GPUTextureFormat gColorFormat;
extern SDL_GPUTextureFormat gDepthFormat;

struct Window {
    SDL_Window* sdlWindow = nullptr;

    int width = 0;
    int height = 0;
    float r = 0.0f, g = 0.0f, b = 0.0f;

    bool should_close = false;

    // Per-frame state. These are only valid between begin_window_frame() and
    // end_window_frame(); a node must not keep them.
    SDL_GPUCommandBuffer* cmd = nullptr;
    SDL_GPUTexture* swapchain = nullptr;

    // The open render pass. A Mesh records its draw calls into this, so it
    // lives on the Window rather than in a global - a global would break the
    // moment two windows exist.
    SDL_GPURenderPass* renderPass = nullptr;

    // Depth texture, recreated on resize. Without one, overlapping geometry
    // resolves by draw order instead of by distance.
    SDL_GPUTexture* depthTexture = nullptr;

    // The size the depth texture was built for, so a resize can be detected
    // without relying on an event arriving.
    int depthTextureWidth = 0;
    int depthTextureHeight = 0;

    // ---- Depth prepass ----
    //
    // When enabled, a frame is TWO render passes instead of one:
    //
    //   pass 1  depth only      - no colour target, writes depth
    //   pass 2  colour          - tests against that depth, does NOT write it
    //
    // The win: in pass 2, a fragment that is behind something nearer fails the
    // depth test and is discarded BEFORE its fragment shader runs. Without a
    // prepass that shader would run and the result be overwritten. So the
    // prepass trades one cheap depth-only rasterisation for skipping expensive
    // shading on every hidden fragment.
    //
    // It only pays when there is OVERDRAW - geometry drawn more than once per
    // pixel. With a handful of separated objects it is a small loss, which is
    // why it is a flag rather than always-on.
    bool depthPrepassEnabled = true;

    // The depth-only pass, open only between begin_depth_prepass() and
    // end_depth_prepass().
    SDL_GPURenderPass* depthPrepass = nullptr;

    // Set while the colour pass is recording, so a mesh knows to disable depth
    // WRITES (the prepass already filled them). Depth TEST stays on, which is
    // what skips hidden fragments.
    bool depthAlreadyWritten = false;

    // ---- DAWN PATH ----
    //
    // Only valid when primeGPUBackend() == GPUBackend::Dawn. The SDL_GPU fields
    // above stay null in that case, and these stay null in the SDL case - the
    // two paths never mix within one window.
    //
    // WHY THE PLATFORM HOLDS THESE: the swapchain is tied to a window, and the
    // window is the platform's. The rendering layer never sees the window, so it
    // cannot create a swapchain itself.
    Prime::GPU::Swapchain* gpuSwapchain = nullptr;

    // The depth texture for this window. Dawn has no equivalent of SDL_GPU's
    // per-window depth texture, so it is created and tracked here.
    Prime::GPU::Texture* gpuDepth = nullptr;

    // The seam pass the platform opened this frame. end_window_frame() closes
    // it. Null outside a frame.
    Prime::GPU::Pass* gpuOwnedPass = nullptr;
};

// Bring up SDL and create the GPU device. Returns false on failure.
bool init_sdl_gpu();

// Create a window and claim it for the GPU device.
Window* create_window(const char* title, int width, int height, float r, float g, float b);

// Frame lifecycle. begin acquires a command buffer and opens a render pass
// clearing colour+depth; the caller records draws in between; end closes the
// pass and submits.
void begin_window_frame(Window* window);
void end_window_frame(Window* window);

// Close the depth-only pass and open the colour pass against the depth it just
// filled. Called between the two draws when a prepass is enabled; a no-op
// otherwise.
void end_depth_prepass(Window* window);

void destroy_window(Window* window);
void cleanup_sdl();

// ---------------------------------------------------------------------------
// Accessors for the GPU seam (Engine/Rendering/GPU/)
// ---------------------------------------------------------------------------
//
// The seam must not read SDL globals directly - that would put SDL back into
// engine code, which is the thing the seam exists to remove. These three small
// functions are the entire SDL surface the seam needs. Keeping them HERE rather
// than in the seam means the seam knows nothing about SDL.
//
// WHY NOT JUST `extern` THE GLOBALS: because a global can change under you
// (gColorFormat is set when the window is created), and a function makes that
// fact visible. A caller that reads a stale global builds a pipeline for the
// wrong format and draws nothing, silently.

// The one GPU device for the process, or nullptr before init_sdl_gpu().
SDL_GPUDevice* primeSDLGPUDevice();

// The swapchain's colour format. Valid only after a window exists.
SDL_GPUTextureFormat primeSDLSwapchainFormat();

// The depth format depth textures use.
SDL_GPUTextureFormat primeSDLDepthFormat();

