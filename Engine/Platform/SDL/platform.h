#pragma once

// ===========================================================================
// Engine/Platform/SDL/platform.h — the windowing platform layer
// ===========================================================================
//
// WHAT THIS IS NOW
// ----------------
// Step 4 removed SDL_GPU. This layer owns WINDOWING and INPUT only; every GPU
// operation goes through the seam in Engine/Rendering/GPU/. That is why no
// SDL_GPU type appears in this header any more.
//
// SDL is still the window system because it solves windowing, input and
// clipboard across X11/Wayland/Windows/macOS in one dependency. It is no longer
// the renderer.
//
// WHY THIS SHAPE
// --------------
// The platform owns the window, so it owns the swapchain — a swapchain is tied
// to a window. But it holds SEAM pointers (Prime::GPU::Swapchain*), not backend
// types, so this header names nothing from Dawn.
//
// THE FRAME
// ---------
//     begin_window_frame(win)   acquire the frame's image, open a pass
//     ...children record draws into the pass...
//     end_window_frame(win)     end the pass, then present
//
// ORDER MATTERS IN end_window_frame: present only AFTER the pass has ended.
// Presenting mid-pass hands the compositor a half-drawn frame.

#include <SDL3/SDL.h>
#include <cstdint>

// The GPU seam's objects. Forward-declared rather than included so this header
// stays free of Dawn types — GPU.hpp is backend-neutral but GPU_Dawn.cpp is not,
// and dragging WebGPU into every file that needs a Window would be a needless
// dependency.
namespace Prime::GPU { class Swapchain; class Texture; class Pass; class Device; }

struct Window {
    SDL_Window* sdlWindow = nullptr;

    int width = 0;
    int height = 0;
    float r = 0.0f, g = 0.0f, b = 0.0f;

    bool should_close = false;

    // ---- THE SWAPCHAIN ----
    //
    // The presentable images for this window. Created by the seam from native
    // handles SDL exposes; owned here because the window owns it.
    Prime::GPU::Swapchain* gpuSwapchain = nullptr;

    // ---- THE DEPTH TEXTURE ----
    //
    // Recreated on resize. Without one, overlapping geometry resolves by draw
    // order instead of by distance — the same trap as a GL context with no depth
    // attachment.
    Prime::GPU::Texture* gpuDepth = nullptr;

    // The size the depth texture was built for, so a resize can be detected
    // without relying on an event arriving.
    int depthTextureWidth = 0;
    int depthTextureHeight = 0;

    // ---- THE OPEN PASS ----
    //
    // The seam pass the platform opened this frame. end_window_frame() closes
    // it. Null outside a frame.
    Prime::GPU::Pass* gpuOwnedPass = nullptr;

    // Set while a frame is recording, so a mesh knows which pipeline to bind.
    //
    // WHY THIS STILL EXISTS: a mesh reads it as `inPrepass = !depthAlreadyWritten`
    // to choose between its depth pipeline and its colour pipeline. Dawn records
    // ONE colour+depth pass, so the flag is always true here — but the mesh code
    // still reads it, and removing the concept would churn Mesh for no gain.
    bool depthAlreadyWritten = false;

    // ---- DEPTH PREPASS ----
    //
    // NOT YET IMPLEMENTED IN THE DAWN PATH.
    //
    // A prepass is an OPTIMISATION, not a correctness requirement: it records
    // depth-only first, then a colour pass that tests against it, so hidden
    // fragments never run their fragment shader. The Dawn path currently records
    // one colour+depth pass, which produces the same picture — verified, 5916
    // pixels on both.
    //
    // The flag is kept so PRIME_NO_PREPASS and the accessor still work, and so
    // adding the prepass later is additive. Setting it today changes nothing,
    // and that is stated here rather than left to look like a bug.
    bool depthPrepassEnabled = true;
};

// Bring up SDL's window system. Returns false on failure.
//
// NOTE THE NAME: it no longer creates a GPU device — Dawn owns the GPU. It is
// the platform's init, mirroring cleanup_platform().
bool init_platform();

// Create a window and hand its native handles to the seam so a swapchain can be
// built. Returns nullptr on failure, having logged why.
Window* create_window(const char* title, int width, int height, float r, float g, float b);

// Frame lifecycle. begin acquires the frame's image and opens a pass clearing
// colour+depth; the caller records draws in between; end closes the pass and
// presents.
void begin_window_frame(Window* window);
void end_window_frame(Window* window);

void destroy_window(Window* window);
void cleanup_platform();
