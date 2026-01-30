#include "platform.h"

// Global app instance definition
WaylandApp app = {};

// ========== libdecor Callbacks ==========

static void libdecor_frame_configure(struct libdecor_frame *frame,
                                     struct libdecor_configuration *configuration,
                                     void *user_data) {
    Window *window = static_cast<Window*>(user_data);
    
    int width, height;
    if (libdecor_configuration_get_content_size(configuration, frame, &width, &height)) {
        if (width > 0 && height > 0) {
            window->width = width;
            window->height = height;
            if (window->egl_window) {
                wl_egl_window_resize(window->egl_window, width, height, 0, 0);
            }
        }
    }
    
    window->configured = true;
    
    struct libdecor_state *state = libdecor_state_new(window->width, window->height);
    libdecor_frame_commit(frame, state, configuration);
    libdecor_state_free(state);
}

static void libdecor_frame_close(struct libdecor_frame *frame, void *user_data) {
    Window *window = static_cast<Window*>(user_data);
    window->should_close = true;
}

static void libdecor_frame_commit(struct libdecor_frame *frame, void *user_data) {
}

static void libdecor_frame_dismiss_popup(struct libdecor_frame *frame,
                                        const char *seat_name,
                                        void *user_data) {
}

static struct libdecor_frame_interface libdecor_frame_iface = {
    .configure = libdecor_frame_configure,
    .close = libdecor_frame_close,
    .commit = libdecor_frame_commit,
    .dismiss_popup = libdecor_frame_dismiss_popup,
};

static void libdecor_error(struct libdecor *context,
                          enum libdecor_error error,
                          const char *message) {
    fprintf(stderr, "libdecor error (%d): %s\n", error, message);
}

static struct libdecor_interface libdecor_iface = {
    .error = libdecor_error,
};

// ========== Registry callback (simplified) ==========

static void registry_global(void *data, struct wl_registry *registry,
                           uint32_t name, const char *interface, uint32_t version) {
    if (strcmp(interface, wl_compositor_interface.name) == 0) {
        app.compositor = static_cast<wl_compositor*>(
            wl_registry_bind(registry, name, &wl_compositor_interface, 4));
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

    // Get registry and bind compositor
    app.registry = wl_display_get_registry(app.display);
    wl_registry_add_listener(app.registry, &registry_listener, nullptr);
    wl_display_roundtrip(app.display);

    if (!app.compositor) {
        fprintf(stderr, "Failed to bind compositor\n");
        return false;
    }

    // Initialize libdecor
    app.decor_context = libdecor_new(app.display, &libdecor_iface);
    if (!app.decor_context) {
        fprintf(stderr, "Failed to create libdecor context\n");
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
    window->should_close = false;

    // Create Wayland surface
    window->surface = wl_compositor_create_surface(app.compositor);

    // Create libdecor frame (replaces xdg_surface + xdg_toplevel)
    window->decor_frame = libdecor_decorate(app.decor_context, window->surface,
                                           &libdecor_frame_iface, window);
    libdecor_frame_set_title(window->decor_frame, title);
    libdecor_frame_set_app_id(window->decor_frame, "Prime Engine");
    libdecor_frame_map(window->decor_frame);

    // Wait for configure
    while (!window->configured) {
        libdecor_dispatch(app.decor_context, 0);
    }

    // Create EGL window and surface
    window->egl_window = wl_egl_window_create(window->surface, window->width, window->height);
    window->egl_surface = eglCreateWindowSurface(app.egl_display, app.egl_config,
                                                  window->egl_window, nullptr);

    if (window->egl_surface == EGL_NO_SURFACE) {
        fprintf(stderr, "Failed to create EGL surface\n");
        return nullptr;
    }

    eglMakeCurrent(app.egl_display, window->egl_surface, window->egl_surface, app.egl_context);
    if (!gladLoadGLLoader((GLADloadproc)eglGetProcAddress)) {
        fprintf(stderr, "Failed to initialize GLAD\n");
        return nullptr;
    }

    // Initial render
    glViewport(0, 0, window->width, window->height);
    glClearColor(window->r, window->g, window->b, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    eglSwapBuffers(app.egl_display, window->egl_surface);
    wl_surface_commit(window->surface);
    wl_display_flush(app.display);

    return window;
}

void render_window(Window *window) {
    if (window->should_close) return;
    
    // Make this window's surface current
    eglMakeCurrent(app.egl_display, window->egl_surface, window->egl_surface, app.egl_context);

    // Clear with window's color
    glViewport(0, 0, window->width, window->height);
    glClearColor(window->r, window->g, window->b, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);

    // Swap buffers
    eglSwapBuffers(app.egl_display, window->egl_surface);
    wl_surface_commit(window->surface);
}

void destroy_window(Window *window) {
    if (!window) return;
    if (window->egl_surface) eglDestroySurface(app.egl_display, window->egl_surface);
    if (window->egl_window) wl_egl_window_destroy(window->egl_window);
    if (window->decor_frame) libdecor_frame_unref(window->decor_frame);
    if (window->surface) wl_surface_destroy(window->surface);
    free(window);
}

void cleanup_wayland() {
    if (app.egl_context) eglDestroyContext(app.egl_display, app.egl_context);
    if (app.egl_display) eglTerminate(app.egl_display);
    if (app.decor_context) libdecor_unref(app.decor_context);
    if (app.compositor) wl_compositor_destroy(app.compositor);
    if (app.registry) wl_registry_destroy(app.registry);
    if (app.display) wl_display_disconnect(app.display);
}