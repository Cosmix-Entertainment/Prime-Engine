
#pragma once

#include <wayland-client.h>
#include <wayland-egl.h>
#include <EGL/egl.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <libdecor-0/libdecor.h>

#include "../../../third_party_libraries/glad/include/glad/glad.h"

struct Window;

struct WaylandApp {
    struct wl_display *display;
    struct wl_registry *registry;
    struct wl_compositor *compositor;
    struct xdg_wm_base *wm_base;
    struct libdecor *decor_context;
    EGLDisplay egl_display;
    EGLContext egl_context;
    EGLConfig egl_config;
    bool running;
};

struct Window {
    struct wl_surface *surface;
    struct libdecor_frame *decor_frame;
    struct xdg_toplevel *xdg_toplevel;
    struct zxdg_toplevel_decoration_v1 *decoration;
    struct wl_egl_window *egl_window;
    EGLSurface egl_surface;
    int width, height;
    float r, g, b;
    bool configured;
    bool should_close;
};

extern WaylandApp app;

bool init_wayland_egl();
Window* create_window(const char *title, int width, int height, float r, float g, float b);
void render_window(Window *window);
void destroy_window(Window *window);
void cleanup_wayland();

