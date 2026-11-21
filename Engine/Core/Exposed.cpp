#include "Exposed.hpp"

#include <cstdio>
#include <sstream>
#include <iomanip>
#include <chrono>
#include <random>

// The timestamp helper lives here rather than in Proto.cpp because Exposed's
// own logging (TriggerCall) needs it, and Exposed must not depend on the
// runtime. Proto.hpp re-exports the declaration, so existing callers
// (main.cpp, shader.cpp) keep working unchanged.
std::string GetTime() {
    auto now = std::chrono::system_clock::now();
    auto time = std::chrono::system_clock::to_time_t(now);
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        now.time_since_epoch()) % 1000;

    std::stringstream ss;
    ss << std::put_time(std::localtime(&time), "%I:%M:%S");
    ss << '.' << std::setfill('0') << std::setw(3) << ms.count();
    ss << std::put_time(std::localtime(&time), " %p");
    return ss.str();
}

// UUID generation lives here too: it is what a node's identity is made of, so
// it belongs with the node rather than with the runtime.
std::string generateUUIDv4() {
    std::random_device rd;
    std::mt19937_64 gen(rd());
    std::uniform_int_distribution<uint64_t> dis;

    uint64_t random1 = dis(gen);
    uint64_t random2 = dis(gen);

    unsigned char bytes[16];
    for (int i = 0; i < 8; i++) {
        bytes[i] = (random1 >> (i * 8)) & 0xFF;
        bytes[i + 8] = (random2 >> (i * 8)) & 0xFF;
    }

    bytes[6] = (bytes[6] & 0x0F) | 0x40;

    bytes[8] = (bytes[8] & 0x3F) | 0x80;

    std::stringstream ss;
    ss << std::hex << std::setfill('0');

    for (int i = 0; i < 16; i++) {
        ss << std::setw(2) << static_cast<int>(bytes[i]);
        if (i == 3 || i == 5 || i == 7 || i == 9) {
            ss << "-";
        }
    }

    return ss.str();
}

void Exposed::TriggerCall(std::string msg) {
    printf("[%s] [Exposed] [%s : %s] [%s]\n",GetTime().c_str(), name.c_str(), UUID.c_str(), msg.c_str());
}

Exposed::Exposed() {
    UUID = generateUUIDv4();
    TriggerCall("Generated UUIDv4");
}

Exposed::~Exposed() {
    TriggerCall("Deleted");
}

std::string Exposed::getUUID() {
    return UUID;
}

void Exposed::update() {
    TriggerCall("Updated");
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
    // Order: this node's own logic first, then its children. That means a
    // parent gets to set up state before children read it.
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
            TriggerCall("Sweeping Deleted Child '" + (*it)->getUUID() + "'");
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
