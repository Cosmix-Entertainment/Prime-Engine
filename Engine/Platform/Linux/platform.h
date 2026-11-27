
#pragma once

#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>

#include "../../../third_party/glad/include/glad/glad.h"

// This used to be a hand-rolled Wayland/EGL/libdecor layer. SDL now owns every
// one of those handles, so NativeWindow only keeps what the engine itself
// reads: its size, its clear colour, and the close flag.
//
// The struct is called NativeWindow because 'Window' is the engine node
// (Exposed/BuiltIn/Window). Two different things must not share a name.
struct NativeWindow {
    SDL_Window *window;
    SDL_GLContext gl;
    int width, height;
    float r, g, b;
    bool should_close;
};

bool init_platform();
NativeWindow* create_window(const char *title, int width, int height, float r, float g, float b);
void render_window(NativeWindow *window);
void destroy_window(NativeWindow *window);
// Returns true if the whole app was asked to quit (SIGTERM/SIGINT via
// SDL_EVENT_QUIT). The caller decides what to do with it.
bool poll_events();
void cleanup_platform();
