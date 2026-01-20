#ifndef WINDOW_H
#define WINDOW_H

#include <wayland-client.h>
#include <wayland-egl.h>
#include <EGL/egl.h>
#include <GL/gl.h>
extern "C" {
    #include "xdg-shell-client-protocol.h"
}

// Forward declarations
struct Window;

// Shared application state
struct WaylandApp {
    struct wl_display *display;
    struct wl_registry *registry;
    struct wl_compositor *compositor;
    struct xdg_wm_base *wm_base;
    EGLDisplay egl_display;
    EGLContext egl_context;
    EGLConfig egl_config;
    bool running;
};

// Per-window state
struct Window {
    struct wl_surface *surface;
    struct xdg_surface *xdg_surface;
    struct xdg_toplevel *xdg_toplevel;
    struct wl_egl_window *egl_window;
    EGLSurface egl_surface;
    int width, height;
    float r, g, b;
    bool configured;
};

// Global app instance
extern WaylandApp app;

// Function declarations
bool init_wayland_egl();
Window* create_window(const char *title, int width, int height, float r, float g, float b);
void render_window(Window *window);
void destroy_window(Window *window);
void cleanup_wayland();

#endif // WINDOW_H