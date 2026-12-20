
#pragma once

#include <SDL3/SDL.h>
#include <SDL3/SDL_video.h>
#include <stdio.h>
#include <stdlib.h>
#include <string>
#include <vector>

#include "../OS/IO/O/log/log.hpp"

#include "../../../third_party/glad/include/glad/glad.h"

namespace Prime::Panes {

    static std::string GetSDLVersion();

    // Which native handle kind a window carries, so a consumer knows which
    // fields below are meaningful. SDL picks the driver, so this is recorded
    // rather than assumed.
    enum class NativeKind {
        None,     // SDL did not give us a handle (should not happen)
        Wayland,  // nativeDisplay + nativeSurface
        Xlib      // nativeDisplay + nativeWindow
    };

    struct NWindow {
        SDL_Window *window;
        SDL_GLContext gl;
        int width, height;
        float r, g, b;
        bool should_close;
        std::string name;

        // ---- native handle ------------------------------------------------
        // What a Vulkan surface needs. Raw pointers, NOT Xlib/wayland-client
        // types, because SDL hands them over already resolved - which is how
        // Xlib's macro war (None/Success/Bool as bare tokens) stays out of the
        // engine entirely.
        NativeKind nativeKind = NativeKind::None;
        void *nativeDisplay = nullptr;   // wl_display*  or  Display*
        void *nativeSurface = nullptr;   // wl_surface*  (wayland only)
        uint64_t nativeWindow = 0;       // Window XID    (xlib only)
    };

    // Latest input state, refreshed by every Poll(). Mouse position is in
    // window pixels (top-left origin); wheel is accumulated over the poll's
    // events and reset each poll.
    struct InputState {
        float mouseX = 0.0f, mouseY = 0.0f;
        bool left = false, middle = false, right = false;
        float wheelX = 0.0f, wheelY = 0.0f;
        bool space = false, shift = false, ctrl = false;

        // Key edges: true only on the poll where the key went down (auto-repeat
        // ignored), cleared at the start of every Poll. Indexed by SDL scancode.
        bool keyPressed[SDL_SCANCODE_COUNT] = {};

        // Double-click on the top drag strip of a borderless window. SDL's
        // Wayland/X11 hit-test consumes the button-DOWN there (it starts a
        // native move), so the app only sees button-up events; Panes pairs two
        // quick left-button ups near the same spot into this flag. True only on
        // the poll it happens; cleared every Poll.
        bool doubleClick = false;
        float doubleClickX = 0.0f, doubleClickY = 0.0f;

        // Relative mouse motion accumulated since the previous Poll (SDL
        // resets its accumulator when read). Used while panning: relative mouse
        // mode locks the cursor in place and reports motion as deltas.
        float relativeX = 0.0f, relativeY = 0.0f;
    };

    struct C {
        static C& gI() {
            static C instance;
            return instance;
        }

        static std::vector<NWindow*> gWindows;

        C(const C&) = delete;
        C& operator=(const C&) = delete;
        C(C&&) = delete;
        C& operator=(const C&&) = delete;

        bool Initialize();
        void Deinitialize();

        bool Poll();

        const InputState& GetInput() const { return input; }

        void RenderWindow(NWindow *window);

        // Borderless windows have no OS titlebar (no title, minimize/maximize/
        // close). To keep them resizable and movable, CreateWindow installs an
        // SDL hit-test callback: a thin border around every edge resizes via
        // the native WM/compositor (xdg_toplevel_resize on Wayland,
        // _NET_WM_MOVERESIZE on X11, WM_NCHITTEST on Windows), and a top drag
        // strip moves the window. Default false: Prime apps keep decorations
        // unless they opt in. Call before CreateWindow.
        void SetBorderless(bool b) { borderless = b; }
        bool GetBorderless() const { return borderless; }

        // Width of the right end of the top drag strip that is NOT draggable,
        // so app-drawn controls there (window buttons) receive clicks. Edge
        // and corner resize zones still win over this. Call before CreateWindow.
        void SetDragStripRightInset(int px) { dragStripRightInset = px; }
        int GetDragStripRightInset() const { return dragStripRightInset; }

        NWindow* CreateWindow(int width, int height, float r, float g, float b, const char *title = "Default");
        void DestroyWindow(NWindow *window);

        private:
            C() = default;
            ~C() = default;

            InputState input;
            bool borderless = false;
            int dragStripRightInset = 0;

            // Last left-button-up seen on the top drag strip, for double-click
            // pairing (see InputState::doubleClick).
            bool hasLastTopUp = false;
            Uint64 lastTopUpTicks = 0;
            float lastTopUpX = 0.0f, lastTopUpY = 0.0f;
    };

}