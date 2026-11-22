#pragma once

#include <cstdint>
#include <string>
#include <vector>

// ===========================================================================
// Engine/Core/Exposed/subsystems/Handle.hpp - a safe reference to a node
// ===========================================================================
//
// WHY A HANDLE AND NOT A POINTER
// ------------------------------
// A raw Exposed* is fine while the node lives, and a dangling pointer the
// moment it is deleted. Nothing warns you; the pointer just points at freed
// memory, or at a NEW node that happened to reuse the address. That is the
// class of bug that already cost this project once: GetView() held a second
// copy of every node pointer, and deleting through the tree left dangling
// entries behind.
//
// A handle is an INDIRECT reference: it names a slot in a table the runtime
// owns, and the runtime is the only thing that turns a handle back into a
// pointer. If the node is gone, that lookup returns nullptr instead of a
// dangling pointer.
//
// WHY A GENERATION COUNTER
// ------------------------
// An index alone is not enough. Delete node A from slot 3, create node B, and
// B reuses slot 3 - so a stale handle to A would silently resolve to B. That
// is the same dangling bug wearing a disguise.
//
// The generation fixes it: every time a slot is reused, its generation is
// bumped. A handle stores the generation it was issued with, so a handle from
// before the reuse no longer matches and resolves to nullptr. This is the
// standard slot-map / generational-index technique.
//
// WHY NOT A UUID
// --------------
// The engine used to give every node a UUID string. Measured cost: 31.28 us
// per node (89% of Exposed construction) - a std::random_device call, a
// mt19937_64, a stringstream, and a heap allocation, to produce 36 characters
// that only ever appeared in a log line. Nothing ever resolved a UUID back to
// an object, and RequestCreate's returned UUID was discarded at every call
// site.
//
// A handle is 8 bytes and ~0.0009 us. It identifies a node just as precisely,
// it can be resolved back to the node, and it is safe across deletion.

// A reference to a node that survives the node being deleted.
//
// Default-constructed is INVALID (generation 0), which is the honest starting
// state: a handle that names nothing.
struct Handle {
    // Which slot in the runtime's table this handle refers to.
    uint32_t index = 0;

    // Which incarnation of that slot. Zero means "never issued", so a
    // default-constructed Handle is invalid. Real handles start at 1.
    uint32_t generation = 0;

    bool valid() const { return generation != 0; }

    bool operator==(const Handle& other) const {
        return index == other.index && generation == other.generation;
    }

    bool operator!=(const Handle& other) const { return !(*this == other); }

    // A short human-readable form for log lines, e.g. "#4.1" (slot 4,
    // generation 1). Two nodes are never confused because the generation
    // distinguishes reuses of the same slot.
    //
    // Defined here rather than in the .cpp because it is a formatting detail
    // of the type itself, and keeping it inline means no link dependency on
    // Handle.cpp just to print a handle.
    std::string describe() const {
        if (!valid()) return "#none";
        return "#" + std::to_string(index) + "." + std::to_string(generation);
    }
};

// ---------------------------------------------------------------------------
// HandleTable: the runtime's side of handles
// ---------------------------------------------------------------------------
//
// Two parallel vectors rather than one vector of structs: resolving a handle
// touches only `slots`, so the generations (needed only on release and
// allocate) stay out of the cache line being read. That is a micro-optimisation
// not worth much today, but it costs nothing to get right from the start.
//
// The table does NOT own nodes - the tree does. It only records where they are,
// so that a handle can find one again.

class Exposed;   // forward declaration: the table stores pointers, not objects

class HandleTable {
    public:
        // Register a node and return the handle that names it.
        //
        // Reuses a freed slot when one is available, bumping that slot's
        // generation - which is what invalidates any handle still pointing at
        // the previous occupant.
        Handle allocate(Exposed* node);

        // Turn a handle back into a node, or nullptr when the node is gone
        // (deleted, or never allocated). This is the ONLY safe way to get from
        // a handle to a pointer.
        Exposed* resolve(Handle handle) const;

        // Mark a node's slot free. Its generation is bumped, so every existing
        // handle to it stops resolving.
        void release(Handle handle);

        // How many slots are currently live. Diagnostic only.
        size_t liveCount() const;

        // Record which CLASS a node is. Set by RequestCreate, which is the one
        // place that knows the class name (it looked it up in the database).
        //
        // WHY IT LIVES HERE AND NOT ON Exposed: Autoject knows the class name
        // at compile time, but Autoject is the FIRST base of a PrimeExposed
        // class, so its constructor runs BEFORE the Exposed subobject exists -
        // writing into it then would be undefined behaviour. The runtime table
        // has no such ordering problem, and RequestCreate already has the name
        // in hand.
        void setTypeName(Handle handle, const char* name);

        // The class name recorded for this node, or nullptr when it was not
        // created through RequestCreate (or is dead).
        const char* typeNameOf(Handle handle) const;

    private:
        std::vector<Exposed*> slots;         // index -> node, or nullptr if free
        std::vector<uint32_t> generations;   // index -> current generation
        std::vector<const char*> typeNames;  // index -> class name, or nullptr
        std::vector<uint32_t> freeSlots;     // reusable indices
};

// The single table, created on first use. A function-local static for the same
// reason as GetRoot() and exposedDB::GetData(): no static-initialisation-order
// problem.
HandleTable& handleTable();
