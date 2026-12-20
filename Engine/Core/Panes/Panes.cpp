
#include "Panes.hpp"
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_version.h>
#include <SDL3/SDL_video.h>
#include <string>

namespace Prime::Panes {

    // gWindows is a static member, so it is DECLARED in the header and must be
    // DEFINED exactly once, here. Declaring it without this line leaves every
    // user of it with an undefined symbol at link time.
    std::vector<NWindow*> C::gWindows;

    namespace {

        // Hit-test regions for a borderless window: every edge/corner within
        // kEdge pixels resizes (native WM/compositor driven), and the strip
        // below the top edge drags the window. The callback may fire at any
        // time from any thread of the OS's choosing, so it allocates nothing.
        constexpr int kBorderlessEdge = 6;
        constexpr int kBorderlessDragStrip = 32;

        SDL_HitTestResult SDLCALL BorderlessHitTest(SDL_Window *win,
                                                    const SDL_Point *area,
                                                    void *data) {
            int w = 0, h = 0;
            SDL_GetWindowSize(win, &w, &h);

            bool left = area->x < kBorderlessEdge;
            bool right = area->x >= w - kBorderlessEdge;
            bool top = area->y < kBorderlessEdge;
            bool bottom = area->y >= h - kBorderlessEdge;

            if (top && left) return SDL_HITTEST_RESIZE_TOPLEFT;
            if (top && right) return SDL_HITTEST_RESIZE_TOPRIGHT;
            if (bottom && left) return SDL_HITTEST_RESIZE_BOTTOMLEFT;
            if (bottom && right) return SDL_HITTEST_RESIZE_BOTTOMRIGHT;
            if (left) return SDL_HITTEST_RESIZE_LEFT;
            if (right) return SDL_HITTEST_RESIZE_RIGHT;
            if (top) return SDL_HITTEST_RESIZE_TOP;
            if (bottom) return SDL_HITTEST_RESIZE_BOTTOM;

            // No titlebar: an invisible top strip is the window's move handle.
            // Its right end can be excluded so app-drawn window buttons there
            // receive clicks instead of dragging the window.
            if (area->y < kBorderlessDragStrip) {
                C* self = static_cast<C*>(data);
                int inset = self ? self->GetDragStripRightInset() : 0;
                if (inset > 0 && area->x >= w - inset) return SDL_HITTEST_NORMAL;
                return SDL_HITTEST_DRAGGABLE;
            }
            return SDL_HITTEST_NORMAL;
        }

    } // namespace

    static std::string GetSDLVersion() {
        // SDL3 packs the version into ONE int as major*1000000 + minor*1000 +
        // patch, and SDL_version.h provides the extractors. SDL2 used bit
        // shifts, so the SDL2 pattern here printed nonsense: 3005000 >> 24 is
        // 0, giving "0.45.218" instead of "3.5.0".
        int v = SDL_GetVersion();
        std::string result;

        result += std::to_string(SDL_VERSIONNUM_MAJOR(v)) + ".";
        result += std::to_string(SDL_VERSIONNUM_MINOR(v)) + ".";
        result += std::to_string(SDL_VERSIONNUM_MICRO(v));

        return result;
    }


    bool C::Initialize() {
        OS::IO::O::log("Panes", "Initialize", "Panes Initialize Running");
        OS::IO::O::log("Panes", "Initialize", "SDL Version '%s'", GetSDLVersion().c_str());
        const char *forced = getenv("PRIME_VIDEO_DRIVER");

        if (forced && *forced) {
            SDL_SetHint(SDL_HINT_VIDEO_DRIVER, forced);
        }

        if (!SDL_Init(SDL_INIT_VIDEO)) {
            OS::IO::O::log("Panes", "Initialize", "SDL_Init failed '%s'", SDL_GetError());
            return false;
        }

        OS::IO::O::log("Panes", "Initialize", "Video Driver '%s'", SDL_GetCurrentVideoDriver());
        return true;
    }

    NWindow* C::CreateWindow(int width, int height, float r, float g, float b, const char *title) {
        // Depth buffer BEFORE the window: the attribute is read at context
        // creation, so setting it later has no effect.
        SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);

        // ---- GL context, or not -------------------------------------------
        // On Wayland a wl_surface can only be driven by ONE client at a time.
        // SDL's EGL window surface and Vulkan's WSI both attach buffers to the
        // SAME wl_surface, so holding a GL context makes vkCreateSwapchainKHR
        // fail with VK_ERROR_SURFACE_LOST_KHR (-1000000000), then "Surface is
        // not supported".
        //
        // PROVEN, not assumed: with the GL context skipped, BOTH swapchains
        // succeed and teardown is clean; with it, both fail.
        //
        // X11 does NOT have this problem - one X11 window carries separate GLX
        // and Vulkan drawables - so x11 keeps its GL context and the GL clear
        // path, and only wayland goes Vulkan-only.
        //
        // PRIME_NO_GL forces it either way, which is how the experiment ran.
        const char *driver = SDL_GetCurrentVideoDriver();
        bool noGl = getenv("PRIME_NO_GL") != nullptr
                    || (driver && SDL_strcmp(driver, "wayland") == 0);

        // RESIZABLE: without this flag SDL creates a fixed-size window and the
        // compositor refuses to resize it. Atmosphere tracks the new pixel
        // size every frame and rebuilds the swapchain, so the flag is all the
        // window needs to opt into resizing.
        //
        // BORDERLESS: no OS titlebar (title, minimize/maximize/close). The
        // hit-test callback installed below restores edge resizing and adds a
        // top drag strip, so a borderless window stays fully usable.
        SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE;
        if (borderless) flags |= SDL_WINDOW_BORDERLESS;
        if (!noGl) flags |= SDL_WINDOW_OPENGL;
        SDL_Window *sdlWindow = SDL_CreateWindow(title, width, height, flags);

        if (!sdlWindow) {
            OS::IO::O::log("Panes", "Create Window", "SDL_CreateWindow failed '%s'", SDL_GetError());
            return nullptr;
        }

        if (borderless) {
            if (SDL_SetWindowHitTest(sdlWindow, BorderlessHitTest, this)) {
                OS::IO::O::log("Panes", "Create Window",
                    "Borderless: hit-test installed (edge %dpx resize, top %dpx drag strip)",
                    kBorderlessEdge, kBorderlessDragStrip);
            } else {
                OS::IO::O::log("Panes", "Create Window",
                    "Borderless: SDL_SetWindowHitTest failed '%s'", SDL_GetError());
            }
        }

        SDL_GLContext gl = nullptr;
        if (!noGl) {
            gl = SDL_GL_CreateContext(sdlWindow);
            if (!gl) {
                OS::IO::O::log("Panes", "Create Window", "SDL_GL_CreateContext failed '%s'", SDL_GetError());
                SDL_DestroyWindow(sdlWindow);
                return nullptr;
            }
            SDL_GL_MakeCurrent(sdlWindow, gl);

            // glad wants void*(*)(const char*); SDL_GL_GetProcAddress returns
            // void(*)(void). The lambda's cast bridges the two - without it
            // gladLoadGLLoader fails.
            if (!gladLoadGLLoader((GLADloadproc)+[](const char *n) -> void* {
                    return (void*)SDL_GL_GetProcAddress(n);
                })) {
                OS::IO::O::log("Panes", "Create Window", "Failed to initialize GLAD");
                SDL_GL_DestroyContext(gl);
                SDL_DestroyWindow(sdlWindow);
                return nullptr;
            }
        }

        NWindow *window = new NWindow{};
        window->window = sdlWindow;
        window->gl = gl;
        window->width = width;
        window->height = height;
        window->r = r;
        window->g = g;
        window->b = b;
        window->should_close = false;
        window->name = title;

        // ---- native handle ------------------------------------------------
        // Recorded here, at creation, so a consumer (a Vulkan surface) has it
        // ready without asking SDL again later. The DRIVER decides which fields
        // mean anything - SDL picks it, so it is read, not assumed.
        //
        // SDL resolves the pointers for us, so neither Xlib.h nor
        // wayland-client.h is needed here: that keeps Xlib's macro war
        // (None/Success/Bool/Status as bare tokens) out of the engine.
        // `driver` was already read above, when deciding whether to make a GL
        // context, so it is reused rather than asked for twice.
        SDL_PropertiesID props = SDL_GetWindowProperties(sdlWindow);

        if (driver && SDL_strcmp(driver, "wayland") == 0) {
            window->nativeKind = NativeKind::Wayland;
            window->nativeDisplay = SDL_GetPointerProperty(props,
                SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER, nullptr);
            window->nativeSurface = SDL_GetPointerProperty(props,
                SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER, nullptr);
        } else if (driver && SDL_strcmp(driver, "x11") == 0) {
            window->nativeKind = NativeKind::Xlib;
            window->nativeDisplay = SDL_GetPointerProperty(props,
                SDL_PROP_WINDOW_X11_DISPLAY_POINTER, nullptr);
            // The X11 window is a NUMBER, not a pointer: a Window XID.
            window->nativeWindow = (uint64_t)SDL_GetNumberProperty(props,
                SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0);
        }

        if (window->nativeKind == NativeKind::None) {
            OS::IO::O::log("Panes", "Create Window",
                "No native handle for driver '%s' - a Vulkan surface cannot be made",
                driver ? driver : "null");
        } else {
            OS::IO::O::log("Panes", "Create Window", "Native handle '%s' (display %p, surface %p, window %llu)",
                driver, window->nativeDisplay, window->nativeSurface,
                (unsigned long long)window->nativeWindow);
        }

        gWindows.push_back(window);

        // Initial clear, so the window is never shown undefined. Skipped when
        // there is no GL context (PRIME_NO_GL) - glad never loaded, so these are
        // null-pointer calls, which is exactly what segfaulted the experiment.
        if (!noGl) {
            glViewport(0, 0, width, height);
            glClearColor(r, g, b, 1.0f);
            glClear(GL_COLOR_BUFFER_BIT);
            SDL_GL_SwapWindow(sdlWindow);
        }

        return window;
    }

    void C::RenderWindow(NWindow *window) {
        if (!window || window->should_close) return;

        SDL_Window* sdlWindow = window->window;
        SDL_SetWindowTitle(sdlWindow, window->name.c_str());

        // No GL context (the PRIME_NO_GL experiment): glad never loaded, so
        // every gl* call below would be a null-pointer call. Vulkan owns the
        // surface instead, so the frame is presented through NRI elsewhere.
        if (!window->gl) return;

        SDL_GL_MakeCurrent(window->window, window->gl);

        glViewport(0, 0, window->width, window->height);
        glClearColor(window->r, window->g, window->b, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);

        // ---- PROOF OF LIFE -------------------------------------------------
        // Reading pixels back is the only way to prove this function ran and
        // actually wrote the expected colour. A log line in Process() would only
        // prove Process() was called, not that the frame reached the screen.
        // Gated by PRIME_PIXELS so it costs nothing when unset.
        //
        // This lives HERE rather than in platform.cpp because Window now draws
        // through Panes, so the platform's render_window never runs and its
        // probe would have silently stopped proving anything.
        static int frame = 0;
        frame++;
        if (getenv("PRIME_PIXELS") && (frame == 20 || frame == 40)) {
            unsigned char px[4] = {0, 0, 0, 0};
            // Read the centre pixel: no window resize can move it off-screen.
            glReadPixels(window->width / 2, window->height / 2, 1, 1,
                         GL_RGBA, GL_UNSIGNED_BYTE, px);
            // Expected = the window colour passed to CreateWindow (0, 0.3, 0.4)
            // scaled to 0..255 -> 0, 76, 102. Print raw so a mismatch is visible.
            printf("[Panes] [frame %d] PIXELS %d %d %d %d (expected 0 76 102)\n",
                   frame, px[0], px[1], px[2], px[3]);
        }

        SDL_GL_SwapWindow(window->window);
    }

    bool C::Poll() {
        bool quitRequested = false;
        SDL_Event event;

        // Wheel deltas accumulate over this poll's events and reset each frame.
        input.wheelX = 0.0f;
        input.wheelY = 0.0f;

        // Key edges last only this poll; clear before collecting events.
        for (int i = 0; i < SDL_SCANCODE_COUNT; ++i) input.keyPressed[i] = false;
        input.doubleClick = false;

        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_EVENT_QUIT) {
                // SDL turns SIGTERM/SIGINT into this event. Without reading it
                // the signal is swallowed and the process runs forever.
                quitRequested = true;
            } else if (event.type == SDL_EVENT_KEY_DOWN) {
                // Edge only: auto-repeat is ignored, so holding Ctrl+Z does
                // not flood the undo stack.
                if (!event.key.repeat && event.key.scancode < SDL_SCANCODE_COUNT) {
                    input.keyPressed[event.key.scancode] = true;
                }
            } else if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
                // Mark the window whose ID matches - not every window.
                for (NWindow *w : gWindows) {
                    if (SDL_GetWindowID(w->window) == event.window.windowID) {
                        w->should_close = true;
                        break;
                    }
                }
            } else if (event.type == SDL_EVENT_MOUSE_WHEEL) {
                input.wheelX += event.wheel.x;
                input.wheelY += event.wheel.y;
            } else if (event.type == SDL_EVENT_MOUSE_BUTTON_UP) {
                // Borderless top strip: SDL's hit-test consumed the button-down
                // (it started a native move), so this is the only event we get
                // for a click there. Pair two quick left-button ups near the
                // same spot into a double-click. The right inset (app-drawn
                // window buttons) and the resize edges are excluded.
                if (borderless && event.button.button == SDL_BUTTON_LEFT) {
                    float x = event.button.x, y = event.button.y;
                    int w = 0, h = 0;
                    if (SDL_Window *win = SDL_GetWindowFromID(event.button.windowID)) {
                        SDL_GetWindowSize(win, &w, &h);
                    }
                    bool inStrip = y >= 0.0f && y < (float)kBorderlessDragStrip &&
                                   x >= 0.0f && x < (float)(w - dragStripRightInset);
                    if (inStrip) {
                        Uint64 now = SDL_GetTicks();
                        auto near = [](float a, float b) {
                            return (a > b ? a - b : b - a) <= 8.0f;
                        };
                        if (hasLastTopUp && now - lastTopUpTicks <= 500 &&
                            near(x, lastTopUpX) && near(y, lastTopUpY)) {
                            input.doubleClick = true;
                            input.doubleClickX = x;
                            input.doubleClickY = y;
                            hasLastTopUp = false;
                        } else {
                            hasLastTopUp = true;
                            lastTopUpTicks = now;
                            lastTopUpX = x;
                            lastTopUpY = y;
                        }
                    }
                }
            }
        }

        // Mouse position and buttons come from the live state rather than
        // events: an app only needs "where is it and what is held now".
        float mx = 0.0f, my = 0.0f;
        Uint32 buttons = SDL_GetMouseState(&mx, &my);
        input.mouseX = mx;
        input.mouseY = my;
        input.left = (buttons & SDL_BUTTON_LMASK) != 0;
        input.middle = (buttons & SDL_BUTTON_MMASK) != 0;
        input.right = (buttons & SDL_BUTTON_RMASK) != 0;

        // Relative motion since the last Poll (SDL resets the accumulator when
        // read, so exactly one reader per frame). In relative mouse mode this
        // is the only motion there is: the cursor stays locked in place.
        float rx = 0.0f, ry = 0.0f;
        SDL_GetRelativeMouseState(&rx, &ry);
        input.relativeX = rx;
        input.relativeY = ry;

        const bool* keys = SDL_GetKeyboardState(nullptr);
        input.space = keys && keys[SDL_SCANCODE_SPACE];
        input.shift = keys && (keys[SDL_SCANCODE_LSHIFT] || keys[SDL_SCANCODE_RSHIFT]);
        input.ctrl = keys && (keys[SDL_SCANCODE_LCTRL] || keys[SDL_SCANCODE_RCTRL]);

        return quitRequested;
    }

    void C::DestroyWindow(NWindow *window) {
        if (!window) return;

        // A pointer that is no longer in gWindows has ALREADY been torn down.
        // That is what makes this safe to call twice, which matters at shutdown:
        // Deinitialize() destroys every window, then the exposedDB view's static
        // destructor runs at exit and ~Window calls this again with the same,
        // now-freed pointer. Without this check the second call dereferenced
        // freed memory and glibc aborted with "free(): invalid pointer".
        bool found = false;
        for (auto it = gWindows.begin(); it != gWindows.end(); ++it) {
            if (*it == window) { gWindows.erase(it); found = true; break; }
        }
        if (!found) return;

        if (window->gl) SDL_GL_DestroyContext(window->gl);
        if (window->window) SDL_DestroyWindow(window->window);
        delete window;
    }

    void C::Deinitialize() {
        // Tear down every window still alive BEFORE SDL_Quit, so no GL context is
        // destroyed after the video subsystem it belongs to has gone.
        //
        // Copies the list first: DestroyWindow erases from gWindows while we
        // iterate it. Going through DestroyWindow (rather than repeating its
        // body) means there is ONE teardown path, so the "already destroyed"
        // guard above covers this route too.
        std::vector<NWindow*> live = gWindows;
        for (NWindow *w : live) {
            DestroyWindow(w);
        }

        SDL_Quit();
    }

}