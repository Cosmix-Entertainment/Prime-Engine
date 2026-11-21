
#include "Exposed/BuiltIn/Window_Exposed.hpp"

#include "Exposed/BuiltIn/Transform/Transform.hpp"

#include "Exposed/BuiltIn/Mesh/Mesh.hpp"

#include "Exposed/BuiltIn/Camera/Camera.hpp"

#include <chrono>
#include <thread>

// Finds the first child of `root` of type T. Returns nullptr if none.
// A small helper because dynamic_cast scanning is about to happen three times
// and writing the loop out each time hides what main() is actually doing.
template <typename T>
static T* findRootChild() {
    for (size_t i = 0; i < GetRoot().childCount(); ++i) {
        T* found = dynamic_cast<T*>(GetRoot().getChildren()[i].get());
        if (found != nullptr) return found;
    }
    return nullptr;
}

// Moves the first root child of type T under `newParent`. Returns the moved
// node, or nullptr if it was not found.
template <typename T>
static T* moveRootChildTo(Exposed* newParent) {
    for (size_t i = 0; i < GetRoot().childCount(); ++i) {
        T* found = dynamic_cast<T*>(GetRoot().getChildren()[i].get());
        if (found == nullptr) continue;
        auto detached = found->detach();
        newParent->attach(detached);
        return found;
    }
    return nullptr;
}

int main() {
    // Bring up SDL and create the GPU device. Everything below needs it: a
    // window cannot be claimed for a device that does not exist yet.
    if (!init_sdl_gpu()) {
        printf("[%s] [Main] [SDL/GPU Init Failed]\n", GetTime().c_str());
        return 1;
    }

    // Creation order matters: the mesh needs a live GL context, so the window
    // must exist first.
    RequestCreate("TLWindow", "Main (DEBUG)");
    RequestCreate("Transform", "Main (DEBUG)");
    RequestCreate("Mesh", "Main (DEBUG)");
    RequestCreate("Camera", "Main (DEBUG)");
    app.running = true;

    TLWindow* window = findRootChild<TLWindow>();
    if (window == nullptr) {
        printf("[%s] [Main] [No Window Found]\n", GetTime().c_str());
        return 1;
    }

    // The camera stays a root child - it is a sibling of the window, not a
    // child of it. The window just points at it.
    Camera* camera = findRootChild<Camera>();
    if (camera != nullptr) {
        // Pull the camera back so the triangle is comfortably in view, and
        // tilt it slightly so you can tell 3D from a flat 2D triangle.
        camera->setPosition(Vec3(0.0f, 0.4f, 2.0f));
        camera->setTarget(Vec3(0.0f, 0.0f, 0.0f));
        window->setCamera(camera);
        printf("[%s] [Main] [Camera Attached To Window]\n", GetTime().c_str());
    } else {
        printf("[%s] [Main] [No Camera Found]\n", GetTime().c_str());
    }

    // The mesh must be a child of the window, because a window draws its
    // children. Move it out of the root and onto the window.
    Mesh* mesh = moveRootChildTo<Mesh>(window);
    if (mesh != nullptr) {
        // Spin around Y at roughly one revolution every 3 seconds.
        // 2*pi / 3 ≈ 2.09 radians per second.
        mesh->setSpin(Vec3(0.0f, 2.09f, 0.0f));
        printf("[%s] [Main] [Mesh Attached To Window And Spinning]\n", GetTime().c_str());
    }

    // The frame loop. SDL events are pumped inside TLWindow::update(), which
    // runs as part of Update() - so there is no separate pump here. That is a
    // real simplification: the Wayland version had to hand-pump the display
    // before every Update() or eglSwapBuffers would block.
    while (ProtoInfo::ProtoDoingCycle) {
        Update();
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }

    RegistryShutdown();

    // The tree is destroyed by RegistryShutdown above; only after that is it
    // safe to tear down the GPU device and SDL itself.
    cleanup_sdl();
    return 0;
}
