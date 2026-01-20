#include "platform.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

// Global app instance definition
WaylandApp app = {};

// ========== Listener Callbacks ==========

static void xdg_wm_base_ping(void *data, struct xdg_wm_base *wm_base, uint32_t serial) {
    xdg_wm_base_pong(wm_base, serial);
}

static const struct xdg_wm_base_listener wm_base_listener = {
    .ping = xdg_wm_base_ping,
};

static void xdg_surface_configure(void *data, struct xdg_surface *xdg_surface, uint32_t serial) {
    Window *window = static_cast<Window*>(data);
    xdg_surface_ack_configure(xdg_surface, serial);
    window->configured = true;
}

static const struct xdg_surface_listener xdg_surface_listener = {
    .configure = xdg_surface_configure,
};

static void xdg_toplevel_configure(void *data, struct xdg_toplevel *toplevel,
                                   int32_t width, int32_t height, struct wl_array *states) {
    Window *window = static_cast<Window*>(data);
    if (width > 0 && height > 0) {
        window->width = width;
        window->height = height;
        if (window->egl_window) {
            wl_egl_window_resize(window->egl_window, width, height, 0, 0);
        }
    }
}

static void xdg_toplevel_close(void *data, struct xdg_toplevel *toplevel) {
    app.running = false;
}

static const struct xdg_toplevel_listener xdg_toplevel_listener = {
    .configure = xdg_toplevel_configure,
    .close = xdg_toplevel_close,
};

static void registry_global(void *data, struct wl_registry *registry,
                           uint32_t name, const char *interface, uint32_t version) {
    if (strcmp(interface, wl_compositor_interface.name) == 0) {
        app.compositor = static_cast<wl_compositor*>(
            wl_registry_bind(registry, name, &wl_compositor_interface, 4));
    } else if (strcmp(interface, xdg_wm_base_interface.name) == 0) {
        app.wm_base = static_cast<xdg_wm_base*>(
            wl_registry_bind(registry, name, &xdg_wm_base_interface, 1));
        xdg_wm_base_add_listener(app.wm_base, &wm_base_listener, nullptr);
    }
}

static void registry_global_remove(void *data, struct wl_registry *registry, uint32_t name) {
    // Handle global removal if needed
}

static const struct wl_registry_listener registry_listener = {
    .global = registry_global,
    .global_remove = registry_global_remove,
};

// ========== Public Functions ==========

bool init_wayland_egl() {
    // Connect to Wayland
    app.display = wl_display_connect(nullptr);
    if (!app.display) {
        fprintf(stderr, "Failed to connect to Wayland\n");
        return false;
    }

    // Get registry and bind globals
    app.registry = wl_display_get_registry(app.display);
    wl_registry_add_listener(app.registry, &registry_listener, nullptr);
    wl_display_roundtrip(app.display);

    if (!app.compositor || !app.wm_base) {
        fprintf(stderr, "Failed to bind Wayland interfaces\n");
        return false;
    }

    // Initialize EGL
    app.egl_display = eglGetDisplay(static_cast<EGLNativeDisplayType>(app.display));
    if (app.egl_display == EGL_NO_DISPLAY) {
        fprintf(stderr, "Failed to get EGL display\n");
        return false;
    }

    EGLint major, minor;
    if (!eglInitialize(app.egl_display, &major, &minor)) {
        fprintf(stderr, "Failed to initialize EGL\n");
        return false;
    }

    eglBindAPI(EGL_OPENGL_API);

    // Choose EGL config
    EGLint config_attribs[] = {
        EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
        EGL_RED_SIZE, 8,
        EGL_GREEN_SIZE, 8,
        EGL_BLUE_SIZE, 8,
        EGL_ALPHA_SIZE, 8,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT,
        EGL_NONE
    };

    EGLint num_configs;
    if (!eglChooseConfig(app.egl_display, config_attribs, &app.egl_config, 1, &num_configs)) {
        fprintf(stderr, "Failed to choose EGL config\n");
        return false;
    }

    // Create shared EGL context
    EGLint context_attribs[] = {
        EGL_CONTEXT_MAJOR_VERSION, 3,
        EGL_CONTEXT_MINOR_VERSION, 3,
        EGL_NONE
    };

    app.egl_context = eglCreateContext(app.egl_display, app.egl_config, EGL_NO_CONTEXT, context_attribs);
    if (app.egl_context == EGL_NO_CONTEXT) {
        fprintf(stderr, "Failed to create EGL context\n");
        return false;
    }

    app.running = true;
    return true;
}

Window* create_window(const char *title, int width, int height, float r, float g, float b) {
    Window *window = static_cast<Window*>(calloc(1, sizeof(Window)));
    window->width = width;
    window->height = height;
    window->r = r;
    window->g = g;
    window->b = b;
    window->configured = false;

    // Create Wayland surface
    window->surface = wl_compositor_create_surface(app.compositor);

    // Create XDG surface
    window->xdg_surface = xdg_wm_base_get_xdg_surface(app.wm_base, window->surface);
    xdg_surface_add_listener(window->xdg_surface, &xdg_surface_listener, window);

    // Create XDG toplevel
    window->xdg_toplevel = xdg_surface_get_toplevel(window->xdg_surface);
    xdg_toplevel_add_listener(window->xdg_toplevel, &xdg_toplevel_listener, window);
    xdg_toplevel_set_title(window->xdg_toplevel, title);

    // Commit surface to trigger configure
    wl_surface_commit(window->surface);

    // Wait for configure
    while (!window->configured) {
        wl_display_dispatch(app.display);
    }

    // Create EGL window and surface
    window->egl_window = wl_egl_window_create(window->surface, width, height);
    window->egl_surface = eglCreateWindowSurface(app.egl_display, app.egl_config, 
                                                  window->egl_window, nullptr);

    if (window->egl_surface == EGL_NO_SURFACE) {
        fprintf(stderr, "Failed to create EGL surface\n");
        return nullptr;
    }

    return window;
}

void render_window(Window *window) {
    // Make this window's surface current
    eglMakeCurrent(app.egl_display, window->egl_surface, window->egl_surface, app.egl_context);

    // Clear with window's color
    glViewport(0, 0, window->width, window->height);
    glClearColor(window->r, window->g, window->b, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);

    // Swap buffers
    eglSwapBuffers(app.egl_display, window->egl_surface);
}

void destroy_window(Window *window) {
    if (!window) return;
    
    if (window->egl_surface) eglDestroySurface(app.egl_display, window->egl_surface);
    if (window->egl_window) wl_egl_window_destroy(window->egl_window);
    if (window->xdg_toplevel) xdg_toplevel_destroy(window->xdg_toplevel);
    if (window->xdg_surface) xdg_surface_destroy(window->xdg_surface);
    if (window->surface) wl_surface_destroy(window->surface);
    free(window);
}

void cleanup_wayland() {
    if (app.egl_context) eglDestroyContext(app.egl_display, app.egl_context);
    if (app.egl_display) eglTerminate(app.egl_display);
    if (app.wm_base) xdg_wm_base_destroy(app.wm_base);
    if (app.compositor) wl_compositor_destroy(app.compositor);
    if (app.registry) wl_registry_destroy(app.registry);
    if (app.display) wl_display_disconnect(app.display);
}