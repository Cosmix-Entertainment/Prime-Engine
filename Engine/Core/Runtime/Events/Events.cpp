#include "Events.hpp"

#include "../../Log/Engine.hpp"

#include "../runtime.hpp"   // for GetRoot(), Exposed

#include <cstdio>
#include <cstring>
#include <vector>

// ---------------------------------------------------------------------------
// Type registry
// ---------------------------------------------------------------------------
//
// Types are identified by their ADDRESS. That is what makes registration open:
// two declarations of the same EventType object are the same type, and there is
// no central enum to extend. The id is assigned on first use.
//
// A function-local static so it is constructed on first use, which sidesteps
// static-initialisation-order problems - the same trick GetRoot() uses.

struct RegistryEntry {
    const EventType* type;
    EventId id;
};

static std::vector<RegistryEntry>& registry() {
    static std::vector<RegistryEntry> r;
    return r;
}

EventId eventIdOf(const EventType& type) {
    for (size_t i = 0; i < registry().size(); ++i) {
        if (registry()[i].type == &type) return registry()[i].id;
    }

    // First use: assign the next id. 64 is the current ceiling because the
    // subscription mask is a uint64_t; see Events.h.
    EventId id = static_cast<EventId>(registry().size());
    if (id >= 64) {
        Prime::log("Events", nullptr,
                   "ERROR: More Than 64 Event Types Registered, '%s' Ignored",
                   type.name ? type.name : "?");
        return 63;   // clamp rather than shift past the mask width (UB)
    }

    registry().push_back({&type, id});
    return id;
}

// ---------------------------------------------------------------------------
// Payload arena
// ---------------------------------------------------------------------------
//
// emitWith<T> copies the payload into this arena so it stays valid for exactly
// the duration of one dispatch. This is what makes it safe to emit a stack
// payload from a function that returns before dispatch runs.
//
// The arena is reset at the start of every dispatch, so payloads never outlive
// the frame that produced them.

static std::vector<char>& arena() {
    static std::vector<char> a;
    return a;
}

void emitCopy(const EventType& type, const void* data, size_t bytes) {
    size_t offset = arena().size();
    arena().resize(offset + bytes);
    if (bytes > 0 && data != nullptr) {
        std::memcpy(arena().data() + offset, data, bytes);
    }

    Event e;
    e.type = &type;
    e.payload = arena().data() + offset;
    emit(e);
}

// ---------------------------------------------------------------------------
// Queue
// ---------------------------------------------------------------------------

static std::vector<Event>& queue() {
    static std::vector<Event> q;
    return q;
}

void emit(const Event& event) {
    queue().push_back(event);
}

void clearEvents() {
    queue().clear();
    arena().clear();
}

// ---------------------------------------------------------------------------
// Dispatch
// ---------------------------------------------------------------------------

// Delivers one event to any node in this subtree that asked for its type.
//
// Recursion is fine: the tree is shallow, and the walk cannot be mutated
// mid-flight because deletion is deferred (requestDeletion only sets flags;
// sweep() runs later). A handler may therefore safely call requestDeletion().
static void deliver(Exposed* node, const Event& event, uint64_t bit) {
    // Parent before child, matching the order of tick().
    if (node->isListeningFor(*event.type)) {
        node->onEvent(event);
    }

    const auto& children = node->getChildren();
    for (size_t i = 0; i < children.size(); ++i) {
        deliver(children[i].get(), event, bit);
    }
}

void dispatchEvents() {
    if (queue().empty()) return;

    // Swap the queue out BEFORE delivering. Anything emitted by a handler lands
    // in the now-empty queue and is delivered next frame. Without this, a
    // handler emitting the same event would re-enter dispatch forever.
    std::vector<Event> pending;
    pending.swap(queue());

    Exposed& root = GetRoot();
    for (size_t i = 0; i < pending.size(); ++i) {
        const Event& event = pending[i];
        if (event.type == nullptr) continue;

        const auto& children = root.getChildren();
        for (size_t c = 0; c < children.size(); ++c) {
            deliver(children[c].get(), event, 0);
        }
    }

    // Payloads lived only for this dispatch; drop them now.
    arena().clear();
}
