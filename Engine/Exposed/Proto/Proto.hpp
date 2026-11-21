
#pragma once

#include <iostream>
#include <string>
#include <sstream>
#include <iomanip>
#include <functional>
#include <unordered_map>
#include <memory>
#include <vector>
#include <chrono>

// Exposed (the node base) lives in Engine/Core/Exposed.hpp now. This file is
// the runtime: the tree owner, the frame loop, and the class database.
//
// The split matters because the two change for different reasons. Exposed is
// the node contract; Proto.hpp is PRuntime/Update(). Keeping them apart means a
// change to the frame loop cannot force a recompile of every node.
#include "../../Core/Exposed.hpp"

// The class database and the PrimeExposed registration macro.
#include "../../Core/Registry.hpp"

std::string GetTime();

std::string generateUUIDv4();

struct WindowRegistry {
    inline static int howManyWindowsAreOnScreen = 0;
};

struct ProtoInfo {
    inline static int cycle = 0;
    inline static bool ProtoDoingCycle = true;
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

// exposedDB lives in Core/Registry.hpp now, alongside the PrimeExposed macro
// that fills it. It is included above.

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

std::string RequestCreate(const char* what, const char* where);

void RegistryShutdown();

void Update();

// The single tree owner. Created once on first use.
PRuntime& GetRoot();

// PRM_RegisterClass used to live here. It has been replaced by PrimeExposed,
// which is declared in Core/Registry.hpp and written INSIDE the class body:
//
//     class Camera : public VisualInstance3D {
//         PrimeExposed(Camera);
//     public:
//         ...
//     };
//
// That removes the #ClassName stringification and makes forgetting to register
// impossible. See Registry.hpp for how it works.
