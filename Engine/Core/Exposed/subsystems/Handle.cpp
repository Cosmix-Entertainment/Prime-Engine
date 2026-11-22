#include "Handle.hpp"

#include "../Exposed.hpp"

// The runtime side of handles. This file is the ONLY place that turns a Handle
// into an Exposed*, which is what makes handles safe: if every dereference goes
// through resolve(), there is exactly one place to get the liveness check right.

Handle HandleTable::allocate(Exposed* node) {
    uint32_t index;

    if (!freeSlots.empty()) {
        // Reuse a freed slot. The generation was already bumped in release(),
        // so any handle still pointing at the previous occupant is now stale -
        // it will fail the generation check in resolve().
        index = freeSlots.back();
        freeSlots.pop_back();
    } else {
        // No free slot: extend the table. A brand-new slot starts at
        // generation 1, because generation 0 means "invalid handle".
        index = static_cast<uint32_t>(slots.size());
        slots.push_back(nullptr);
        generations.push_back(1);
        typeNames.push_back(nullptr);
    }

    slots[index] = node;
    return Handle{ index, generations[index] };
}

Exposed* HandleTable::resolve(Handle handle) const {
    // A default-constructed handle names nothing.
    if (!handle.valid()) return nullptr;

    // Out of range: the handle was never issued by this table (or the table
    // shrank, which it never does). Returning nullptr is the honest answer.
    if (handle.index >= slots.size()) return nullptr;

    // The generation check is the whole point. If the slot was reused since
    // this handle was issued, the generations differ and the handle is stale -
    // even though the index is still in range.
    if (generations[handle.index] != handle.generation) return nullptr;

    // The slot is live but empty (should not happen, but cheap to check).
    return slots[handle.index];
}

void HandleTable::release(Handle handle) {
    if (!handle.valid()) return;
    if (handle.index >= slots.size()) return;
    if (generations[handle.index] != handle.generation) return;   // already stale

    // Clear the pointer FIRST, so nothing can resolve to the node while the
    // slot is between occupants.
    slots[handle.index] = nullptr;

    // Forget the class name as well: the slot no longer names that class.
    typeNames[handle.index] = nullptr;

    // Bump the generation. Every handle issued for this incarnation stops
    // resolving from this moment.
    generations[handle.index] += 1;

    // Hand the slot back for reuse.
    freeSlots.push_back(handle.index);
}

size_t HandleTable::liveCount() const {
    size_t n = 0;
    for (Exposed* node : slots) {
        if (node != nullptr) ++n;
    }
    return n;
}

void HandleTable::setTypeName(Handle handle, const char* name) {
    if (!handle.valid()) return;
    if (handle.index >= slots.size()) return;
    if (generations[handle.index] != handle.generation) return;   // stale
    typeNames[handle.index] = name;
}

const char* HandleTable::typeNameOf(Handle handle) const {
    if (!handle.valid()) return nullptr;
    if (handle.index >= slots.size()) return nullptr;
    if (generations[handle.index] != handle.generation) return nullptr;
    return typeNames[handle.index];
}

HandleTable& handleTable() {
    // Function-local static: constructed on first use, so there is no
    // static-initialisation-order problem. Same reasoning as GetRoot().
    static HandleTable table;
    return table;
}
