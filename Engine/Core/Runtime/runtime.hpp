
#pragma once

#include <string>

// ===========================================================================
// Engine/Core/Runtime/runtime.hpp - the runtime: tree owner, frame loop, spawn
// ===========================================================================
//
// This was Engine/Exposed/Proto/Proto.hpp. It moved here for two reasons:
//
//   1. The name. "Proto" meant nothing - it was the leftover of the very first
//      prototype, when this file WAS the whole engine. It now holds three
//      distinct things and deserves a name that says what they are.
//
//   2. The location. Proto.hpp lived inside Engine/Exposed/, implying it was
//      part of the object model. It is not: Exposed is the node CONTRACT, and
//      this file is the thing that drives the tree. Putting the runtime under
//      Exposed/ made every node's include path pretend the dependency ran the
//      other way.
//
// What is deliberately NOT here any more:
//
//   - Exposed (the node base)      -> Engine/Core/Exposed/Exposed.hpp
//   - the class database + macro   -> Engine/Core/Registry/Registry.hpp
//   - event types and dispatch     -> Engine/Core/Runtime/Events/Events.hpp
//
// The dependency direction is now: Runtime -> Core (Exposed, Registry).
// Nothing in Core includes Runtime, so the object model stays free of the
// frame loop. That is the same split that made Exposed movable out of Proto in
// the first place.
//
// EVENTS: Events.{hpp,cpp} are in Engine/Core/ alongside Exposed, not here.
// Events.hpp is a leaf (it includes only <cstddef>/<cstdint>), so Core/Exposed/Exposed.hpp
// can include it without a cycle. Events.cpp does include this file for
// GetRoot(), but a .cpp depending on a header creates no cycle - only headers
// that include each other do. So the layering is: Events.hpp <- Exposed.hpp <-
// Runtime.hpp, and Events.cpp sits above Runtime as a translation unit.
#include "../Exposed/Exposed.hpp"

// The class database and the PrimeExposed registration macro.
#include "../Registry/Registry.hpp"

// How many windows are currently on screen. Owned here rather than by a window
// because the runtime is what decides the engine has no visible surface left
// and should begin cleanup.
struct WindowRegistry {
    inline static int howManyWindowsAreOnScreen = 0;
};

// Per-frame state shared by every node.
struct PRuntimeInfo {
    inline static int cycle = 0;

    // The main loop's condition. False means the engine is shutting down and
    // main() should leave its while loop. Set to false by Update() when the
    // tree empties.
    //
    // This used to be called ProtoDoingCycle - a leftover of the days when
    // this file was called Proto, and "Proto" meant nothing by then. The name
    // now says what it controls.
    inline static bool EngineRunning = true;

    inline static bool EngineCleanup = false;

    // Seconds since the previous frame, computed once per Update() so every
    // node sees the same value. Animation must be driven by this, not by
    // counting frames: a frame-count-driven animation runs twice as fast on a
    // 120 Hz monitor as on 60 Hz.
    inline static float deltaTime = 0.0f;

    // Seconds since the engine started. Useful for anything that needs a
    // clock rather than a per-frame step.
    inline static float elapsedTime = 0.0f;
};

// exposedDB lives in Core/Registry/Registry.hpp, alongside the PrimeExposed macro that
// fills it. It is included above.

// The tree owner. A regular Exposed subclass, so anything we later need to add
// to the root has somewhere natural to live (state, a name, settings) without
// polluting Exposed itself.
//
// It owns the root of the object tree: RequestCreate() attaches new objects
// here, Update() ticks and sweeps here. Having this be its own type rather
// than a bare Exposed is what makes the ownership story explicit - there is
// exactly one thing in the engine that owns the tree, and it is named.
class PRuntime : public Exposed {
    public:
        PRuntime();
        virtual ~PRuntime();

        // Ticks every child subtree, then sweeps any deletion requests.
        // Deliberately does NOT call Exposed::tick() on itself, because its
        // own update() would print noise every frame.
        void runCycle();

        // True if the tree is empty, which is what ends the engine loop.
        bool isEmpty() const;
};

// Spawn a class by name and attach it somewhere. Returns a Handle naming the
// new node - not a UUID string, and not a raw pointer. Resolve it later with
// handleTable().resolve() to get the node back, or nullptr if it has been
// deleted. See Core/Exposed/subsystems/Handle.hpp.
//
// `attachTo` says WHERE the new node goes:
//   - a valid Handle  -> attach under that node (its parent)
//   - an invalid Handle (the default) -> attach under the tree root, PRuntime
//
// WHY A PARENT ARGUMENT RATHER THAN TWO FUNCTIONS
// ----------------------------------------------
// Creating a node and attaching it are always done together - a node created
// and never attached is unreachable and leaks until shutdown. Having one
// function do both means that mistake cannot be made.
//
// Call this from OnReady(), not from a constructor: during construction the
// object is incomplete and its own handle does not resolve yet. OnReady() runs
// after the node is complete and in the tree, which is exactly when spawning a
// component is safe.
Handle RequestCreate(const char* what, const char* where,
                     Handle attachTo = Handle{});

void RegistryShutdown();

void Update();

// The single tree owner. Created once on first use.
PRuntime& GetRoot();
