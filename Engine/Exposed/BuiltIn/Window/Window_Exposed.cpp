
#include "Window_Exposed.hpp"

// For the swapchain: the window is what hands Atmosphere its native handle.
#include "../../../Core/Atmosphere/Atmosphere.hpp"
#include <SDL3/SDL_video.h>


Window::Window() {
    name = "Window";
    newWin = Prime::Panes::C::gI().CreateWindow(width, height, 0.0f, 0.3f, 0.4f, "HEY BRODDA");
    // The swapchain is attached on the first Process(), not here - see Process.
};

bool Window::GetFullSceen() {
    return FullScreen;
}

void Window::SetFullScreen(bool val) {
    FullScreen = val;
    SDL_SetWindowFullscreen(newWin->window, FullScreen);
}

Window::~Window() {
    // Detach BEFORE DestroyWindow: the swapchain is built on the window's
    // surface, so it has to go while that surface still exists.
    if (newWin) Prime::Atmosphere::C::gI().DetachWindow(newWin->window);
    Prime::Panes::C::gI().DestroyWindow(newWin);
};

// Returns a COPY of the native window struct. A copy, not a pointer, because the
// caller only reads it - it needs window/gl to make a context current or to pull
// the native handle out for a swapchain. Copying means a caller cannot null out
// the node's own newWin, and the node keeps sole ownership.
Prime::Panes::NWindow Window::RetrieveNative() {
    return *newWin;
}

void Window::SetSize(int newWidth, int newHeight) {
    // The parameters used to be named width/height, which SHADOW the Window's
    // own members of the same name - so only newWin->width was set and the
    // Window's own width stayed 500. Process() resizes SDL from the Window's
    // members every frame, so it snapped the window back to 500x500 while the
    // swapchain stayed 2560x1440: the triangle drew at the image centre, well
    // outside the visible area. Renaming makes the shadowing impossible.
    width = newWidth;
    height = newHeight;
    newWin->width = newWidth;
    newWin->height = newHeight;
    SDL_SetWindowSize(newWin->window, newWidth, newHeight);
}

void Window::Process() {
    newWin->name = Title;
    
    if (newWin->should_close) {
        // POLICY: the window knows the reason to stop, so it asks. The engine
        // loop only reads the flag, so adding another reason later (a quit
        // menu item, a scene finish) means calling this too - not editing
        // Update() again.
        queue_deletion = true;
        // NOT Registry::Shutdown(). Shutdown erases every DataClass, which
        // erases every `fields` vector - so after the first window closes,
        // anything still live throws "Reflected member not found" out of
        // FindFieldOrThrow's .at(ClassName). Deinitialize() already calls it,
        // once, after the tree is gone. The class NAMES survive either way:
        // they are define_static_string, so the map keys outlive the map.
        return;                     // nothing to draw into a closing window
    }
    Prime::Panes::C::gI().RenderWindow(newWin);

    // ---- attach the swapchain, ONCE, AFTER the first frame ----------------
    // WHY NOT IN THE CONSTRUCTOR: on Wayland a wl_surface has no size until the
    // compositor has configured and committed it, and that only happens once a
    // frame has actually been drawn and swapped. Building the swapchain earlier
    // is too early - vkCreateSwapchainKHR returns VK_ERROR_SURFACE_LOST_KHR
    // (-1000000000).
    //
    // WHY AFTER RenderWindow and not before it: RenderWindow's clear + swap is
    // what commits the surface, so the attach has to follow it, not precede it.
    //
    // It also fixes the SECOND window: with the attach in the constructor, window
    // 1's failed swapchain left the wayland state broken enough that window 2's
    // SDL_CreateWindow EGL surface failed too. Both windows now get their EGL
    // contexts before Vulkan touches any surface.
    if (!attached && newWin->nativeKind != Prime::Panes::NativeKind::None) {
        attached = true;            // set first: one attempt, success or not
        int kind = newWin->nativeKind == Prime::Panes::NativeKind::Wayland ? 0 : 1;
        Prime::Atmosphere::C::gI().AttachWindow(
            newWin->window, newWin->nativeDisplay, newWin->nativeSurface,
            newWin->nativeWindow, kind,
            (uint32_t)newWin->width, (uint32_t)newWin->height,
            newWin->r, newWin->g, newWin->b);
    }

    // Present through Vulkan when this window has a swapchain. On wayland there
    // is no GL context, so this is the ONLY thing that puts pixels on screen -
    // skipping it leaves the window blank. On x11 the GL clear above already
    // drew, and presenting too would be two clients on one window; the flag
    // keeps them apart.
    if (attached && !newWin->gl) {
        Prime::Atmosphere::C::gI().PresentWindow(newWin->window, targetId);
    }
}

// Where this window renders. 0 puts it back on the window's own target. An id
// for a target that has since been destroyed is safe: PresentWindow falls back
// to the own target rather than blacking the window.
void Window::SetTarget(uint64_t id) {
    targetId = id;
}