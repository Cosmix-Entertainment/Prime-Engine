
#include "runtime.hpp"

// Needed for runCycle()'s draw phase: the tree is typed as Exposed, but draw()
// lives on VisualInstance3D, so the walk has to know that class exists.
#include "../../Exposed/Rendering/VisualInstance3D.hpp"

// applyBindings() runs at the top of every frame.
#include "Binding/Binding.hpp"

// This file is the runtime: the tree owner, the frame loop, and class lookup by
// name. Exposed's own implementation (TriggerCall, tick, sweep, detach,
// handle allocation) lives in Engine/Core/Exposed.cpp.

PRuntime::PRuntime() {
    SetName("PRuntime");
}

PRuntime::~PRuntime() {
}

void PRuntime::runCycle() {
    // Phase 0: bindings. Applied BEFORE simulation so that every node ticks
    // with already-synced values. If this ran after, a bound field would be one
    // frame stale for whoever reads it during update().
    applyBindings();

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

Handle RequestCreate(const char* what, const char* where, Handle attachTo) {
    auto it = exposedDB::GetData().find(what);
    if (it == exposedDB::GetData().end() || !it->second) {
        Prime::log("Runtime", nullptr, "Error: No Constructor Found For '%s'", what);
        return Handle{};   // invalid handle: names nothing
    }

    Prime::log("Runtime", nullptr, "Create Request Received From '%s'", where);
    Prime::log("Runtime", nullptr, "Created '%s'", what);

    auto obj = it->second();

    // Read the handle BEFORE the move. Reading it afterwards would dereference
    // a moved-from unique_ptr - the bug that segfaulted the very first version
    // of this function, when it read a UUID the same way.
    Handle handle = obj->getHandle();

    // Record which class this node is, so reflection can find its field list
    // later. RequestCreate is the one place that knows the name - it just
    // looked it up in the database. See HandleTable::setTypeName.
    handleTable().setTypeName(handle, what);

    // Decide where this node lives. A valid `attachTo` means "under that node";
    // an invalid one means "under the tree root". Either way the tree ends up
    // as the single owner - there is no second vector holding a copy of this
    // pointer, which was the use-after-free waiting to happen.
    Exposed* parent = attachTo.valid()
        ? handleTable().resolve(attachTo)
        : static_cast<Exposed*>(&GetRoot());

    if (parent == nullptr) {
        // The requested parent has been deleted since the caller asked for it.
        // Falling back to the root would silently put the node somewhere the
        // caller did not ask for, so say so and attach to the root anyway -
        // a node that exists but is unreachable would leak until shutdown.
        Prime::log("Runtime", nullptr,
            "Create '%s': requested parent %s is gone, attaching to root",
            what, attachTo.describe().c_str());
        parent = static_cast<Exposed*>(&GetRoot());
    }

    parent->attach(obj);
    return handle;
}

void RegistryShutdown() {
    for (auto it = exposedDB::GetData().begin(); it != exposedDB::GetData().end();) {
        Prime::log("Register", nullptr, "Unregistering '%s'", it->first.c_str());
        it = exposedDB::GetData().erase(it);
    }
}

void Update() {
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

    PRuntimeInfo::deltaTime = frameDuration.count();
    PRuntimeInfo::elapsedTime = std::chrono::duration<float>(now - started).count();

    // Guard against a pathological first frame or a debugger pause producing
    // a huge delta, which would teleport animated objects across the screen.
    // 0.1s is ~10 fps; anything slower is treated as a hitch, not real time.
    if (PRuntimeInfo::deltaTime > 0.1f) {
        PRuntimeInfo::deltaTime = 0.1f;
    }

    if (WindowRegistry::howManyWindowsAreOnScreen == 0 && PRuntimeInfo::EngineCleanup == false) {
        Prime::log("Runtime", nullptr, "No Visible Surface, Engine Cleanup Initiated");
        PRuntimeInfo::EngineCleanup = true;
    }

    // The tree owns everything now, so emptiness is asked of the root.
    if (GetRoot().isEmpty()) {
        PRuntimeInfo::EngineRunning = false;
        Prime::log("Runtime", nullptr, "Engine Shutdown");
    }

    if (!PRuntimeInfo::EngineCleanup) {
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
    PRuntimeInfo::cycle += 1;
}
