#pragma once

// Events (notifications) between nodes.
//
// Design, and why:
//
//  * Events are TRANSIENT. They are not Exposed nodes. A message needs no UUID,
//    no name, no parent, and no children - and an Exposed is 120 bytes versus
//    an Event's 24. Events are not deletable through the tree and not
//    discoverable in it; they exist only for the duration of one dispatch.
//
//  * Event types are OPEN. Anyone can declare one anywhere, with no central
//    list to edit. A type is an address-taken tag; the registry assigns it an
//    id on first use.
//
//  * Subscriptions live ON the node as a bitmask, not in a list of lambdas. A
//    node that cares about a type sets a bit; when the node is deleted its
//    subscription disappears with it. A std::function bus capturing `this`
//    would outlive the node and dangle - exactly the bug that made GetView()
//    have to be deleted.
//
//  * Dispatch WALKS THE TREE. There is no separate subscriber registry to keep
//    in sync, so there is no second source of truth to corrupt.
//
//  * Emitting QUEUES. Delivery happens once per frame at a single safe point,
//    mirroring queue_deletion + sweep: a handler that deletes a node only marks
//    a flag, so nothing is erased while the tree is being walked.
//
//  * Events emitted DURING a dispatch land in the next frame's queue, so a
//    handler cannot re-enter dispatch and loop forever.
//
// Payload lifetime: `payload` points at caller-owned memory that must stay
// valid until dispatch completes. Handlers must COPY what they need; they must
// not store the pointer. A stack-allocated payload struct is the normal case.

#include <cstddef>
#include <cstdint>

// An event type. Declare one at namespace scope:
//
//     const EventType kWindowResized = {"WindowResized"};
//
// The registry assigns it an id the first time it is used, so types can be
// declared anywhere - engine or user code - with no central list.
struct EventType {
    const char* name;
};

// Ids are assigned lazily from a 64-entry pool. If you ever need more than 64
// distinct event types, widen the mask in Core/Exposed/Exposed.hpp and this counter.
using EventId = uint64_t;

// Look up (or assign) the id for a type. Safe to call from any thread that is
// not concurrently registering; registration normally happens during static
// initialisation or first use, before the engine loop starts.
EventId eventIdOf(const EventType& type);

// Turn an id into the single-bit mask used for subscriptions.
inline uint64_t eventBit(EventId id) {
    return 1ull << id;
}

// Convenience: the mask bit for a type.
inline uint64_t eventBit(const EventType& type) {
    return eventBit(eventIdOf(type));
}

// One event in flight. `payload` is optional; when null the event carries no
// data. When set it must point at a struct whose lifetime covers the dispatch.
struct Event {
    const EventType* type = nullptr;
    void* payload = nullptr;
};

// Queue an event. Safe to call from anywhere - a GL callback, a node's
// update(), a handler during dispatch. Nothing is delivered until
// dispatchEvents() runs.
void emit(const Event& event);

// Queue an event with a typed payload, copying the payload into a per-frame
// arena so it stays valid for exactly this dispatch. Use this rather than
// passing a pointer to a local you cannot guarantee will live long enough.
template <typename T>
void emitWith(const EventType& type, const T& payload) {
    // Implemented in Events.cpp via emitCopy, so this header stays free of the
    // arena's internals.
    extern void emitCopy(const EventType& type, const void* data, size_t bytes);
    emitCopy(type, &payload, sizeof(T));
}

// Deliver every queued event to the nodes that asked for its type. Called once
// per frame from PRuntime::runCycle(), after ticking and before drawing, so a
// listener reacts in the same frame the change was reported.
void dispatchEvents();

// Drop anything still queued, and reset the per-frame payload arena. Used
// during engine shutdown so a stale event cannot be delivered to a tree that is
// being torn down.
void clearEvents();
