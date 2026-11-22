
#include "Exposed/BuiltIn/Window_Exposed.hpp"

#include "Exposed/BuiltIn/Transform3D/Transform3D.hpp"
#include "Exposed/BuiltIn/Player/Player.hpp"

#include "Core/Log/Engine.hpp"

#include "Exposed/BuiltIn/Mesh/Mesh.hpp"

#include "Exposed/BuiltIn/Camera/Camera.hpp"
#include "Core/Runtime/runtime.hpp"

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
    Engine::gInstance().EngineInit();

    // Creation order matters: the mesh needs a live GL context, so the window
    // must exist first.
    RequestCreate("TLWindow", "Main (DEBUG)");
    RequestCreate("Transform3D", "Main (DEBUG)");

    // A Mesh with real geometry, loaded through the ResourceCache.
    //
    // TWO meshes, ONE file. The second RequestCreate asks the cache for the
    // same path and gets the SAME MeshResource back - one parse, one upload,
    // one GPU buffer shared by both. That is the whole point of the cache.
    Handle meshHandle = RequestCreate("Mesh", "Main (DEBUG)");
    Handle mesh2Handle = RequestCreate("Mesh", "Main (DEBUG)");

    // A Player instead of a loose Camera.
    //
    // Player is a COMPOSITION node: it builds and owns a Camera, a Transform3D
    // and five input sensors, and drives the camera from WASD + mouse. The
    // camera is no longer created here because it belongs to the player - the
    // player IS the thing that knows how to look around.
    Handle playerHandle = RequestCreate("Player", "Main (DEBUG)");
    app.running = true;

    TLWindow* window = findRootChild<TLWindow>();
    if (window == nullptr) {
        Prime::log("Main", nullptr, "No Window Found");
        return 1;
    }

    // The window points at the PLAYER'S camera.
    //
    // THE ORDERING PROBLEM, AND WHY OnReady() IS CALLED HERE
    // -----------------------------------------------------
    // OnReady() is LAZY: it runs at the first tick(), not at attach(). So at
    // this point the player has been created but has not yet built its
    // components - camera() returns nullptr, and the window ends up with no
    // camera at all.
    //
    // Verified: without this call the log says "No Player Camera Found", then
    // a moment later the player attaches its camera to a window that is not
    // pointing at it.
    //
    // Calling OnReady() explicitly is safe: it is guarded by has_readied, so
    // the first tick() will not run it a second time. A composition node needs
    // to exist before the code that wires it up can use it, and this is how.
    Player* player = static_cast<Player*>(handleTable().resolve(playerHandle));
    if (player != nullptr) {
        // Build the components NOW rather than at first tick, so this wiring
        // can see them. ready() is idempotent, so tick() will skip OnReady().
        player->ready();

        if (player->camera() != nullptr) {
            window->setCamera(player->camera());
            Prime::log("Main", nullptr, "Player Camera Attached To Window");
        } else {
            Prime::log("Main", nullptr, "Player has no camera after OnReady");
        }
    } else {
        Prime::log("Main", nullptr, "No Player Found");
    }

    // The mesh must be a child of the window, because a window draws its
    // children. Move it out of the root and onto the window.
    Mesh* mesh = static_cast<Mesh*>(handleTable().resolve(meshHandle));
    Mesh* mesh2 = static_cast<Mesh*>(handleTable().resolve(mesh2Handle));

    // Load the same cube into both. The cache means the second load is free.
    Prime::FileSystem::Path cubePath("Assets/cube.obj");
    if (mesh != nullptr && mesh->load(cubePath)) {
        mesh->setPosition(Vec3(-1.2f, 0.0f, 0.0f));
        mesh->setSpin(Vec3(0.0f, 2.09f, 0.0f));
        Prime::log("Main", nullptr, "Mesh 1 Loaded And Spinning");
    }
    if (mesh2 != nullptr && mesh2->load(cubePath)) {
        mesh2->setPosition(Vec3(1.2f, 0.0f, 0.0f));
        mesh2->setSpin(Vec3(0.0f, -2.09f, 0.0f));
        Prime::log("Main", nullptr, "Mesh 2 Loaded And Spinning");
    }

    // Prove the sharing: both meshes must point at the SAME resource object.
    if (mesh != nullptr && mesh2 != nullptr) {
        Prime::log("Main", nullptr,
            "Shared resource: %s (mesh1=%p mesh2=%p, cached=%zu)",
            (mesh->meshResource() == mesh2->meshResource()) ? "YES" : "NO",
            (void*)mesh->meshResource(), (void*)mesh2->meshResource(),
            Prime::resourceCache().size());
    }

    // A window draws its children, so both meshes must be moved onto it.
    moveRootChildTo<Mesh>(window);

    // The frame loop. SDL events are pumped inside TLWindow::update(), which
    // runs as part of Update() - so there is no separate pump here. That is a
    // real simplification: the Wayland version had to hand-pump the display
    // before every Update() or eglSwapBuffers would block.
    // Frame counter for the pixel proof. Sampling a whole row (not one centre
    // pixel) is the honest test: a triangle covers the centre in almost every
    // camera position, so a single-pixel check passes even when nothing drew.
    int frame = 0;
    while (PRuntimeInfo::EngineRunning) {
        Update();
        ++frame;

        // Read pixels back a few times, not every frame - the readback stalls
        // the GPU, and it would distort the frame rate being measured.
        if (frame == 20 || frame == 60) {
            int drawn = window->debugCountDrawnPixels();
            int shades = window->debugCountDistinctBrightness();
            Prime::log("Main", nullptr,
                "Frame %d: PIXELS %d, distinct brightness values %d",
                frame, drawn, shades);
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }

    RegistryShutdown();

    // The tree is destroyed by RegistryShutdown above; only after that is it
    // safe to tear down the GPU device and SDL itself. EngineShutdown() is the
    // mirror of EngineInit(), so init and teardown live in one place.
    Engine::gInstance().EngineShutdown();
    return 0;
}
