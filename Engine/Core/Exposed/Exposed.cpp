
#include "Exposed.hpp"

#include "../Log/Engine.hpp"

// GetTime() used to live here. It has been replaced by Prime::Time::LongNow()
// (Core/OS/Time) and the single Prime::log() entry point, so there is no
// second copy of the clock to drift out of step.

// Node identity used to be a UUID string generated here. It has been replaced
// by Handle (Core/Exposed/subsystems/Handle.hpp): 8 bytes instead of a heap-allocated 36-character
// string, ~0.0009 us instead of 31.28 us, and - unlike the UUID - it can
// actually be resolved back to the node.

void Exposed::TriggerCall(std::string msg) {
    // A node's own log line: "Exposed" is the subsystem, and the node's
    // identity (name : handle) is the `who` field. The message is already
    // assembled by the caller, so it is passed as a "%s" ARGUMENT - never as
    // the format string. That keeps it safe if a name ever contains a '%',
    // and keeps every format string in the engine a literal.
    std::string who = name + " : " + handle.describe();
    Prime::log("Exposed", who.c_str(), "%s", msg.c_str());
}

Exposed::Exposed() {
    // Claim a slot in the runtime's handle table. This is the node's identity
    // for its whole life; resolve() turns it back into a pointer, or nullptr
    // once the node is gone.
    handle = handleTable().allocate(this);
    TriggerCall("Allocated " + handle.describe());
}

Exposed::~Exposed() {
    TriggerCall("Deleted");

    // Free the handle slot. This bumps its generation, so every handle issued
    // for this node now resolves to nullptr rather than to whatever node
    // reuses the slot next.
    handleTable().release(handle);
}

Handle Exposed::getHandle() const {
    return handle;
}

void Exposed::OnReady() {
    // Default does nothing. A node that owns components overrides this.
}

void Exposed::ready() {
    // The flag lives here, so "has OnReady run?" has exactly one owner. A
    // caller cannot set it directly, which means the only way to be ready is
    // to have actually run OnReady().
    if (has_readied) return;
    has_readied = true;
    OnReady();
}

void Exposed::update() {
    // DELIBERATELY EMPTY.
    //
    // This used to TriggerCall("Updated"), which meant every node that did not
    // override update() logged a line EVERY FRAME. A Light3D, which has no
    // per-frame behaviour at all, produced 286 lines in five seconds - the log
    // became unreadable and the I/O cost real time for no information.
    //
    // The rule: a per-frame log line must say something that CHANGES. "Updated"
    // is true of every node on every frame, so it says nothing. Subclasses that
    // do real work can log when they actually change something.
}

void Exposed::listenFor(const EventType& type) {
    listeningMask |= eventBit(type);
}

void Exposed::stopListeningFor(const EventType& type) {
    listeningMask &= ~eventBit(type);
}

bool Exposed::isListeningFor(const EventType& type) const {
    return (listeningMask & eventBit(type)) != 0;
}

void Exposed::onEvent(const Event& event) {
    // Nothing by default. Subclasses that care override this.
    (void)event;
}

void Exposed::SetName(std::string SetName) {
    name = SetName;

    std::string msg = "Set Name To '" + SetName + "'";
    TriggerCall(msg);
}

void Exposed::tick() {
    // The whole tree walk lives here, and it is NOT virtual, so a subclass
    // that overrides update() cannot accidentally stop children from ticking.
    //
    // Order: ready (once), then this node's own logic, then its children.
    // Ready runs FIRST so that a node's components exist before anything reads
    // them - a Mesh's Transform3D must be attached before the mesh draws.
    ready();

    update();

    // Index loop rather than an iterator: if update() caused a child to be
    // queued for deletion we still walk them all this frame; the removal
    // happens in Update() where it is safe to erase.
    for (size_t i = 0; i < children.size(); ++i) {
        children[i]->tick();
    }
}

void Exposed::requestDeletion() {
    queue_deletion = true;

    // Walk up the chain marking every ancestor. The node itself is marked too,
    // so a check at the top of a subtree tells you whether anything inside
    // needs sweeping. Without this the owner would have to descend into every
    // node every frame just to find a deletion request buried at the bottom.
    for (Exposed* walk = this; walk != nullptr; walk = walk->parent) {
        walk->pending_deletion = true;
    }
}

bool Exposed::hasPendingDeletion() const {
    return pending_deletion;
}

std::unique_ptr<Exposed> Exposed::detach() {
    if (parent == nullptr) return nullptr;

    // Find ourselves in the parent's children and take ownership back.
    auto& siblings = parent->children;
    for (auto it = siblings.begin(); it != siblings.end(); ++it) {
        if (it->get() == this) {
            std::unique_ptr<Exposed> mine = std::move(*it);
            siblings.erase(it);
            mine->parent = nullptr;
            TriggerCall("Detached From Parent");
            return mine;
        }
    }
    return nullptr;
}

void Exposed::sweep() {
    // Remove any child that has asked to be deleted, then recurse into the
    // survivors. Erasing the child destroys it and everything under it, which
    // is the "deleting a parent deletes its children" behaviour in action.
    for (auto it = children.begin(); it != children.end();) {
        if ((*it)->queue_deletion) {
            TriggerCall("Sweeping Deleted Child '" + (*it)->getHandle().describe() + "'");
            it = children.erase(it);   // destroys the child and its subtree
        } else {
            (*it)->sweep();
            ++it;
        }
    }
    // Our own subtree no longer contains anything pending.
    pending_deletion = false;
}

size_t Exposed::childCount() const {
    return children.size();
}

Exposed* Exposed::getParent() const {
    return parent;
}

const std::vector<std::unique_ptr<Exposed>>& Exposed::getChildren() const {
    return children;
}
