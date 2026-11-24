#pragma once

#include <string>
#include <memory>
#include <vector>

#include <cstdio>
#include <sstream>
#include <iomanip>
#include <chrono>
#include <random>

// EventType and Event are needed by the listenFor / onEvent declarations below.
// Events.hpp only needs <cstdint>, so this does not pull in rendering or
// platform headers - the object system stays free of those.
//
// This is a ONE-WAY dependency: Exposed.hpp includes Events.hpp, and
// Events.hpp includes nothing from here. That is what makes it safe to keep
// Exposed in its own file instead of bundling it into the runtime. There is no
// cycle to resolve.
//
// Both live in Core/ now, side by side, because they are the same layer: the
// object model and the messages nodes exchange. The runtime sits ABOVE them
// (Core/Runtime/), and nothing here includes it.
#include "../Runtime/Events/Events.hpp"

// Handle: the node's identity. Exposed carries one, so a handle to a node can
// be taken without a lookup, and resolving it goes through the runtime's table
// (which knows when the node is gone).
#include "subsystems/Handle.hpp"

// Prime::log() is declared here, via Engine.hpp, for the same reason GetTime()
// used to be: Registry.hpp's Autoject mixin (a template) calls it inside its
// registration lambda. Inside a template, unqualified lookup only sees
// declarations that appear BEFORE the template definition - a later
// declaration is a hard error ("there are no arguments to 'log' that depend on
// a template parameter"), not a deferred lookup. Including it here fixes that
// ordering, and Engine.hpp pulls in nothing heavy, so there is no cycle.
#include "../Log/Engine.hpp"

// The base of everything in the object tree.
//
// What it is: identity (a Handle), a name, ownership (children), a parent link,
// and the machinery for ticking, deleting, and receiving events.
//
// What it deliberately is NOT: it knows nothing about rendering. No Mat4, no
// math.h, no GL. A node that can be drawn derives from VisualInstance3D
// (Rendering/VisualInstance3D.hpp) which adds draw() on top of this. That split
// is what lets a pure-logic node (a timer, a state machine) live in the same
// tree without dragging rendering headers into the object system.
//
// Why its own file rather than part of the runtime: Runtime.hpp is the runtime
// (PRuntime, Update(), the class database). Exposed is the node contract. They
// change for different reasons, so they live apart.
class Exposed {

    std::string name = "DEFAULT";

    // This node's identity. A Handle is 8 bytes and names a slot in the
    // runtime's table; resolve() turns it back into a pointer, or nullptr when
    // the node has been deleted.
    //
    // It replaced a UUID string. The UUID cost 31.28 us per node (89% of
    // Exposed construction) and nothing ever resolved one back to an object -
    // its only job was making log lines distinguishable, which a handle does
    // just as well for ~0.0009 us. See Handle.hpp for the full reasoning.
    Handle handle;

    protected:
        // Owned children. Because this is a vector of unique_ptr, the
        // destructor destroys every child automatically - that is what makes
        // "deleting a parent deletes its children" true without any manual
        // bookkeeping. Each child's destructor then does the same thing
        // recursively, so a whole tree comes down at once.
        std::vector<std::unique_ptr<Exposed>> children;

        // Raw pointer back up the tree. Safe to keep raw: the parent owns the
        // child, so the parent can never die while the child is alive.
        Exposed* parent = nullptr;

        // Set on a node when it, or anything below it, has requested deletion.
        // Propagated upward by requestDeletion() so an owner can tell cheaply
        // whether it needs to descend into this subtree at all.
        bool pending_deletion = false;

        // Set once OnReady() has run, so it never runs twice - not even if a
        // node is detached and re-attached somewhere else.
        bool has_readied = false;

        // Which event types this node wants. A bitmask, so checking an
        // interest is one AND. Lives on the node rather than in a central
        // subscriber list, which means the subscription dies with the node -
        // no unsubscribe call to forget, and no callback outliving its object.
        //
        // uint64_t: 64 distinct event types. Ids are assigned by the registry
        // in Events.cpp on first use, so types can be declared anywhere.
        uint64_t listeningMask = 0;

    public:

        // This node's handle. Cheap to copy and safe to keep: it stays valid
        // across the node's lifetime, and resolves to nullptr afterwards.
        Handle getHandle() const;

        // ---- NAME ACCESS ----
        //
        // The name is for HUMANS: log lines, binding errors, and now scene
        // files. A scene needs to say "this node" in a way that survives
        // reordering - a Handle is a runtime value and means nothing across a
        // save/load, so the name is what a file records.
        //
        // WHY THESE ARE PUBLIC NOW: name was private and SetName protected, so
        // nothing outside a subclass could read it, and only a subclass could
        // write it. Serialisation has to do both from outside the hierarchy.
        const std::string& GetName() const { return name; }

        // Set the name from outside. Needed when LOADING a scene: the loader
        // creates a node through RequestCreate, which knows only the CLASS name,
        // and then restores the name the file recorded.
        void SetName(std::string n);

    bool queue_deletion = false;
        Exposed();
        virtual ~Exposed();
        void TriggerCall(std::string msg);
        // Called ONCE, after this node is fully constructed AND attached to a
        // parent, before the first update().
        //
        // WHY THIS HOOK EXISTS
        // --------------------
        // A constructor is the wrong place to spawn child nodes or components.
        // During its own constructor an object is not fully built: the
        // most-derived type does not exist yet, and resolving its own handle
        // through the table would touch an object that is still being
        // assembled. It also cannot reach its parent, because attach() has not
        // run.
        //
        // OnReady runs at a point where all of that is true: the object is
        // complete, it is in the tree, its handle resolves safely, and the
        // class database is fully registered (static initialisation finished
        // long before any node is created).
        //
        // This is where a node builds its components: "I am a Mesh, so I need
        // a Transform3D" belongs here, not in the constructor.
        //
        // Runs exactly once. Subclasses override; the default does nothing.
        virtual void OnReady();

        // Ensure OnReady() has run, now. Safe to call any number of times.
        //
        // WHY THIS EXISTS: OnReady() is normally lazy - tick() runs it at the
        // first frame. But code that WIRES UP a composition node needs its
        // components to exist immediately, before any frame. Calling ready()
        // from there builds them on the spot, and the flag makes the first
        // tick() skip it.
        //
        // This is the only sanctioned way to force early readiness; the flag
        // stays private so nothing else can fake it.
        void ready();

        virtual void update();

        // Ask to be told about an event type. Call from a constructor.
        void listenFor(const EventType& type);

        // Stop listening. Rarely needed - deletion removes the subscription
        // automatically - but useful when a node changes role at runtime.
        void stopListeningFor(const EventType& type);

        // True if this node asked for this event type. Used by dispatch.
        bool isListeningFor(const EventType& type) const;

        // Called when an event this node listens for is dispatched. Default
        // does nothing; subclasses override. Delivered once per frame at a
        // single safe point, never mid-tree-walk.
        //
        // The payload is only valid for the duration of this call - copy
        // anything you need out of it.
        virtual void onEvent(const Event& event);

        // Ask to be deleted. Sets queue_deletion (so code that reads the flag
        // keeps working) AND marks every ancestor as having a pending deletion,
        // so the sweep knows it has to walk down to find this node. That is
        // what makes "a child can delete itself" work without the child
        // needing a pointer to the owner of the tree.
        void requestDeletion();

        // True if this node or anything under it has asked to be deleted.
        // The sweep uses this to skip whole subtrees that are unaffected.
        bool hasPendingDeletion() const;

        // Non-virtual on purpose. tick() calls update() (which subclasses
        // override for their own logic) and THEN walks the children. A
        // subclass overriding update() therefore cannot break the tree walk
        // by forgetting to call the base version.
        void tick();

        // Takes ownership ONLY if the attach succeeds. Returns true when the
        // child was attached; false when it was refused (cycle), in which case
        // ownership stays with the caller and the node is untouched.
        //
        // Why a template taking a reference, not `std::unique_ptr<Exposed>`:
        //  - By VALUE would transfer ownership into the parameter before the
        //    body runs, so a refused attach would destroy the node on the way
        //    out. That is the bug this signature exists to prevent.
        //  - A non-template `unique_ptr<Exposed>&` cannot bind to a
        //    `unique_ptr<MyNode>` - the compiler rejects it, so every call
        //    site would need an explicit cast.
        // The template deduces T from whatever derived type you pass, and the
        // reference means nothing moves until the cycle check has passed.
        // The derived->base converting move happens inside push_back.
        template <typename T>
        bool attach(std::unique_ptr<T>& child) {
            if (!child) return false;

            // Refuse to build a cycle. If the child is an ancestor of this
            // node, attaching would create a loop that recurses forever in
            // tick(). The walk happens before any ownership moves.
            for (Exposed* walk = this; walk != nullptr; walk = walk->parent) {
                if (walk == static_cast<Exposed*>(child.get())) {
                    TriggerCall("attach REFUSED: would create a cycle");
                    return false;
                }
            }

            Exposed* raw = child.get();
            raw->parent = this;
            TriggerCall("Attached Child '" + raw->getHandle().describe() + "'");
            // This is the moment ownership transfers. The caller's unique_ptr
            // is nulled, so it can no longer delete the node.
            children.push_back(std::move(child));
            return true;
        }

        size_t childCount() const;
        Exposed* getParent() const;
        const std::vector<std::unique_ptr<Exposed>>& getChildren() const;

        // Walk this subtree and remove any descendant that has asked to be
        // deleted. Called by whatever owns the tree (PRuntime), not by the
        // nodes themselves - a node cannot erase itself from its parent's
        // vector while that vector is being walked.
        void sweep();

        // Move primitive. Removes this object from its parent's children and
        // hands ownership back to the caller, so it can be attached somewhere
        // else. Returns nullptr if this object has no parent (already loose).
        //
        // This is how you relocate a node:
        //     auto node = child->detach();   // now caller owns it
        //     newParent->attach(node);       // now newParent owns it
        std::unique_ptr<Exposed> detach();
};
