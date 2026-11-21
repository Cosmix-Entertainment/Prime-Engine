
#include "Proto.hpp"

// Needed for runCycle()'s draw phase: the tree is typed as Exposed, but draw()
// lives on VisualInstance3D, so the walk has to know that class exists.
#include "../Rendering/VisualInstance3D.hpp"

// Exposed's own implementation (TriggerCall, tick, sweep, detach, GetTime,
// generateUUIDv4) moved to Engine/Core/Exposed.cpp. This file is the runtime:
// the tree owner, the frame loop, and class lookup by name.

PRuntime::PRuntime() {
    SetName("PRuntime");
}

PRuntime::~PRuntime() {
}

void PRuntime::runCycle() {
    // Phase 1: simulation. Every node updates itself and reports state changes.
    for (size_t i = 0; i < childCount(); ++i) {
        getChildren()[i]->tick();
    }

    // Phase 2: delivery. Events queued during phase 1 are dispatched here, so
    // a listener reacts in the SAME frame the change was reported, before
    // anything is drawn. Without this phase the reaction would slip a frame.
    dispatchEvents();

    // Phase 3: presentation. Draw every subtree. Drawing is separate from
    // ticking so that all simulation (and every event reaction) has completed
    // before a single pixel is produced.
    //
    // The root passes nullptr because the root has no camera. Each window in
    // the tree supplies its own matrix to its children. This is why draw()
    // takes a pointer: there is no honest matrix for the root to supply, and
    // inventing one would be the object system pretending to know about
    // rendering.
    //
    // The root passes an empty FrameContext - no camera, no command buffer. A
    // window below it opens the real frame in beginFrame() and supplies its own
    // camera to its children. Anything that needs a projection and does not
    // find one draws nothing, which is the honest outcome.
    FrameContext rootContext;
    for (size_t i = 0; i < childCount(); ++i) {
        // The tree is typed as Exposed; only visual nodes can draw.
        VisualInstance3D* visual =
            dynamic_cast<VisualInstance3D*>(getChildren()[i].get());

        if (visual != nullptr) {
            visual->drawTree(&rootContext);
        }
    }

    // Phase 4: removal. Sweep anything that asked to be deleted this frame.
    // After drawing, so a node that deletes itself still renders one last frame
    // rather than vanishing mid-frame.
    for (size_t i = 0; i < childCount(); ++i) {
        getChildren()[i]->sweep();
    }

    // A top-level child that asked to be deleted is erased by its own sweep()
    // call above only if it has a parent that sweeps it. The root IS the
    // parent, so handle top-level deletions here.
    sweep();
}

bool PRuntime::isEmpty() const {
    return childCount() == 0;
}

PRuntime& GetRoot() {
    // Function-local static: constructed on first call, destroyed at exit.
    // This also sidesteps static-initialisation-order problems - the root
    // does not exist until something asks for it.
    static PRuntime root;
    return root;
}

std::string RequestCreate(const char* what, const char* where) {
    auto it = exposedDB::GetData().find(what);
    if (it == exposedDB::GetData().end() || !it->second) {
        printf("[%s] [ProtoRuntime] [Error: No Constructor Found For '%s']\n", GetTime().c_str(), what);
        return "";
    }

    printf("[%s] [ProtoRuntime] [Create Request Received From '%s']\n", GetTime().c_str(), where);
    printf("[%s] [ProtoRuntime] [Created '%s']\n", GetTime().c_str(), what);
    
    auto obj = it->second();

    std::string uuid = obj->getUUID();

    // The tree root is the single owner. There is no second vector holding a
    // copy of this pointer - that was a use-after-free waiting to happen.
    GetRoot().attach(obj);
    return uuid;
}

void RegistryShutdown() {
    for (auto it = exposedDB::GetData().begin(); it != exposedDB::GetData().end();) {
        printf("[%s] [Register] [Unregistering '%s']\n", GetTime().c_str(), it->first.c_str());
        it = exposedDB::GetData().erase(it);
    }
}

void Update() {

    
    // std::cout << "<Prime>[Sys: ProtoRuntime](Engine Update Cycle {" << ProtoInfo::cycle <<"} sent update information to runtime instance .log file)" << std::endl;

    // Measure this frame's duration ONCE, here, before anything ticks. Every
    // node then reads the same value, so two objects animating at the same
    // speed cannot drift apart because they were ticked at different moments.
    //
    // steady_clock rather than system_clock: system_clock can jump backwards
    // (NTP correction, manual clock change) and would produce a negative delta.
    using Clock = std::chrono::steady_clock;
    static Clock::time_point previous = Clock::now();
    static Clock::time_point started  = previous;

    Clock::time_point now = Clock::now();
    std::chrono::duration<float> frameDuration = now - previous;
    previous = now;

    ProtoInfo::deltaTime = frameDuration.count();
    ProtoInfo::elapsedTime = std::chrono::duration<float>(now - started).count();

    // Guard against a pathological first frame or a debugger pause producing
    // a huge delta, which would teleport animated objects across the screen.
    // 0.1s is ~10 fps; anything slower is treated as a hitch, not real time.
    if (ProtoInfo::deltaTime > 0.1f) {
        ProtoInfo::deltaTime = 0.1f;
    }

    if (WindowRegistry::howManyWindowsAreOnScreen == 0 && ProtoInfo::EngineCleanup == false) {
        printf("[%s] [ProtoRuntime] [No Visible Surface, Engine Cleanup Initiated]\n", GetTime().c_str());
        ProtoInfo::EngineCleanup = true;
    }

    // The tree owns everything now, so emptiness is asked of the root.
    if (GetRoot().isEmpty()) {
        ProtoInfo::ProtoDoingCycle = false;
        printf("[%s] [ProtoRuntime] [Engine Shutdown]\n", GetTime().c_str());
    }

    if (!ProtoInfo::EngineCleanup) {
        GetRoot().runCycle();
    } else {
        // Cleanup means tear the whole tree down. Drop anything still queued
        // first: delivering an event to a tree mid-teardown could touch a node
        // that is about to be destroyed.
        clearEvents();

        while (!GetRoot().isEmpty()) {
            GetRoot().sweep();
            if (!GetRoot().isEmpty()) {
                // Force-remove the first child if it is not queued.
                auto doomed = GetRoot().getChildren()[0]->detach();
            }
        }
    }
    ProtoInfo::cycle += 1;
}

