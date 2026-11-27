#include "platform.h"

#include <vector>

// ---------------------------------------------------------------------------
// SDL platform layer
// ---------------------------------------------------------------------------
// This replaces the hand-rolled Wayland/EGL/libdecor layer. SDL owns the
// display, the surface, the EGL context and the frame decorations, so none of
// those handles appear here any more - NativeWindow only keeps what the engine
// itself reads.
//
// Two things did NOT get simpler and are worth knowing:
//
//  1. glad's loader signature does not match SDL's. glad wants
//     void*(*)(const char*); SDL_GL_GetProcAddress returns void(*)(void).
//     A one-line wrapper bridges them. Without it gladLoadGLLoader fails.
//
//  2. Close detection. SDL delivers SDL_EVENT_WINDOW_CLOSE_REQUESTED as an
//     event, not a flag on the window, so poll_events() has to know which
//     windows exist to mark the right one. That is what the static list below
//     is for.

static std::vector<NativeWindow*> gWindows;

bool init_platform() {
    // PRIME_VIDEO_DRIVER lets a run be forced onto a specific backend, which is
    // the only way to compare them. Otherwise SDL picks what the session offers.
    const char *forced = getenv("PRIME_VIDEO_DRIVER");
    if (forced && *forced) {
        SDL_SetHint(SDL_HINT_VIDEO_DRIVER, forced);
    }

    if (!SDL_Init(SDL_INIT_VIDEO)) {
        fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return false;
    }

    printf("[Platform] [Video driver '%s']\n", SDL_GetCurrentVideoDriver());
    return true;
}

NativeWindow* create_window(const char *title, int width, int height, float r, float g, float b) {
    // Depth buffer BEFORE the window: the attribute is read at context creation,
    // so setting it later has no effect.
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);

    SDL_Window *sdlWindow = SDL_CreateWindow(title, width, height, SDL_WINDOW_OPENGL);
    if (!sdlWindow) {
        fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
        return nullptr;
    }

    SDL_GLContext gl = SDL_GL_CreateContext(sdlWindow);
    if (!gl) {
        fprintf(stderr, "SDL_GL_CreateContext failed: %s\n", SDL_GetError());
        SDL_DestroyWindow(sdlWindow);
        return nullptr;
    }
    SDL_GL_MakeCurrent(sdlWindow, gl);

    // glad wants a different signature than SDL provides - see the note above.
    static auto sdlGetProc = [](const char *name) -> void* {
        return (void*)SDL_GL_GetProcAddress(name);
    };
    if (!gladLoadGLLoader((GLADloadproc)+[](const char *n) -> void* {
            return (void*)SDL_GL_GetProcAddress(n);
        })) {
        fprintf(stderr, "Failed to initialize GLAD\n");
        SDL_GL_DestroyContext(gl);
        SDL_DestroyWindow(sdlWindow);
        return nullptr;
    }
    (void)sdlGetProc;

    NativeWindow *window = new NativeWindow{};
    window->window = sdlWindow;
    window->gl = gl;
    window->width = width;
    window->height = height;
    window->r = r;
    window->g = g;
    window->b = b;
    window->should_close = false;
    gWindows.push_back(window);

    // Initial clear, so the window is never shown undefined.
    glViewport(0, 0, width, height);
    glClearColor(r, g, b, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    SDL_GL_SwapWindow(sdlWindow);

    return window;
}

void render_window(NativeWindow *window) {
    if (!window || window->should_close) return;

    SDL_GL_MakeCurrent(window->window, window->gl);

    glViewport(0, 0, window->width, window->height);
    glClearColor(window->r, window->g, window->b, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);

    // ---- PROOF OF LIFE -------------------------------------------------
    // Reading pixels back is the only way to prove this function ran and
    // actually wrote the expected colour. A log line in Process() would only
    // prove Process() was called, not that the frame reached the screen.
    // Gated by PRIME_PIXELS so it costs nothing when unset.
    static int frame = 0;
    frame++;
    if (getenv("PRIME_PIXELS") && (frame == 20 || frame == 40)) {
        unsigned char px[4] = {0, 0, 0, 0};
        // Read the centre pixel: no window resize can move it off-screen.
        glReadPixels(window->width / 2, window->height / 2, 1, 1,
                     GL_RGBA, GL_UNSIGNED_BYTE, px);
        // Expected = the window colour passed to create_window (0, 0.3, 0.4)
        // scaled to 0..255 -> 0, 76, 102. Print raw so a mismatch is visible.
        printf("[Platform] [frame %d] PIXELS %d %d %d %d (expected 0 76 102)\n",
               frame, px[0], px[1], px[2], px[3]);
    }

    SDL_GL_SwapWindow(window->window);
}

// Returns true if something asked the whole app to quit (SIGTERM/SIGINT, or the
// window manager's quit). The caller decides what to do with that - this file
// does not include Proto.h, so it stays engine-agnostic.
//
// WHY THIS MATTERS: SDL installs a SIGTERM handler by default
// (third_party/SDL/src/events/SDL_quit.c:150) and turns the signal into
// SDL_EVENT_QUIT (:195). If nothing reads that event the signal is swallowed and
// the process runs forever - a `timeout 6` run once survived 4 hours that way
// and had to be SIGKILLed.
bool poll_events() {
    bool quitRequested = false;
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
        if (event.type == SDL_EVENT_QUIT) {
            quitRequested = true;
        } else if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
            // Mark the window whose ID matches - not every window.
            for (NativeWindow *w : gWindows) {
                if (SDL_GetWindowID(w->window) == event.window.windowID) {
                    w->should_close = true;
                    break;
                }
            }
        }
    }
    return quitRequested;
}

void destroy_window(NativeWindow *window) {
    if (!window) return;
    for (auto it = gWindows.begin(); it != gWindows.end(); ++it) {
        if (*it == window) { gWindows.erase(it); break; }
    }
    if (window->gl) SDL_GL_DestroyContext(window->gl);
    if (window->window) SDL_DestroyWindow(window->window);
    delete window;
}

void cleanup_platform() {
    SDL_Quit();
}
