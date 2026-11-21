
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

void destroy_window(Window* window);
void cleanup_sdl();

