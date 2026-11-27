
#include "Proto.hpp"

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

void Exposed::TriggerCall(std::string msg) {
    // The handle replaces the UUID in the log. An invalid handle (before
    // RequestCreate, or after release) prints "-" so it is obvious.
    if (handle.valid()) {
        printf("[%s] [Exposed] [%s : %u.%u] [%s]\n",
               GetTime().c_str(), name.c_str(), handle.index, handle.generation, msg.c_str());
    } else {
        printf("[%s] [Exposed] [%s : -] [%s]\n",
               GetTime().c_str(), name.c_str(), msg.c_str());
    }
}

Exposed::Exposed() {
    TriggerCall("Constructed");
}

Exposed::~Exposed() {
    TriggerCall("Deleted");
}

void Exposed::OnReady() {
    TriggerCall("Readied");
}

void Exposed::Process() {
    TriggerCall("Processed");
}

void Exposed::SetName(std::string SetName) {
    name = SetName;

    std::string msg = "Set Name To '" + SetName + "'";
    TriggerCall(msg);
}

// ---- HandleTable --------------------------------------------------------
// A slot is REUSED, never erased: releasing keeps the index and bumps the
// generation, so an old handle naming that index no longer matches.

Handle HandleTable::add(Exposed* obj) {
    uint32_t index;
    if (!freeSlots.empty()) {
        index = freeSlots.back();
        freeSlots.pop_back();
    } else {
        index = static_cast<uint32_t>(slots.size());
        slots.push_back(Slot{});
    }
    Slot& slot = slots[index];
    // Generation starts at 1, so a fresh handle is valid() and slot 0 works.
    if (slot.generation == 0) slot.generation = 1;
    slot.ptr = obj;
    return Handle{ index, slot.generation };
}

Exposed* HandleTable::resolve(Handle h) const {
    if (h.index >= slots.size()) return nullptr;
    const Slot& slot = slots[h.index];
    // The generation check is the whole point: a stale handle resolves to
    // nullptr instead of silently addressing whatever now owns the slot.
    if (slot.generation != h.generation) return nullptr;
    return slot.ptr;
}

void HandleTable::release(Handle h) {
    if (h.index >= slots.size()) return;
    Slot& slot = slots[h.index];
    if (slot.generation != h.generation) return;   // already released
    slot.ptr = nullptr;
    slot.generation++;                             // invalidates every old handle
    freeSlots.push_back(h.index);
}
// -------------------------------------------------------------------------

Handle RequestCreate(const char* what, const char* where) {
    auto it = exposedDB::GetData().find(what);
    if (it == exposedDB::GetData().end() || !it->second) {
        printf("[%s] [ProtoRuntime] [Error: No Constructor Found For '%s']\n", GetTime().c_str(), what);
        return Handle{};
    }

    printf("[%s] [ProtoRuntime] [Create Request Received From '%s']\n", GetTime().c_str(), where);

    auto obj = it->second();
    Exposed* raw = obj.get();
    exposedDB::GetView().push_back(std::move(obj));

    // Register AFTER the object exists, so the handle is valid from the moment
    // anything can see it.
    raw->handle = exposedDB::GetHandles().add(raw);
    printf("[%s] [ProtoRuntime] [Created '%s' handle %u.%u]\n",
           GetTime().c_str(), what, raw->handle.index, raw->handle.generation);

    // OnReady() runs once, right after the object exists in the view.
    // Why here and not in the constructor: a constructor runs before the object
    // is registered, so a component created in a constructor cannot find its
    // parent yet. OnReady is the first point where the whole object exists.
    raw->OnReady();

    return raw->handle;
}

void RegistryShutdown() {
    for (auto it = exposedDB::GetData().begin(); it != exposedDB::GetData().end();) {
        printf("[%s] [Register] [Unregistering '%s']\n", GetTime().c_str(), it->first.c_str());
        it = exposedDB::GetData().erase(it);
    }
}

void RequestShutdown() {
    ProtoInfo::ProtoDoingCycle = false;
    printf("[%s] [ProtoRuntime] [Engine Shutdown Requested]\n", GetTime().c_str());
}

void Update() {
    // std::cout << "<Prime>[Sys: ProtoRuntime](Engine Update Cycle {" << ProtoInfo::cycle <<"} sent update information to runtime instance .log file)" << std::endl;

    // NOTE: there used to be a "view is empty -> stop" check here. It was
    // wrong as POLICY: main.cpp creates a Window AND a Transform, only the
    // Window ever queues deletion, so the Transform outlived it and the view
    // never emptied. The loop then ran forever and had to be SIGKILLed.
    // Shutdown is now requested explicitly by whoever knows the reason.
    // The view-empty state is still reachable and still means "nothing to do",
    // so it is logged, but it no longer decides anything on its own.

for (auto iterator = exposedDB::GetView().begin(); iterator != exposedDB::GetView().end(); ) {
    if ((*iterator)->queue_deletion) {
        // Release BEFORE erase: the destructor runs during erase, and the
        // handle must be invalidated first so anything still holding it
        // resolves to nullptr from here on. Releasing after erase would need
        // the object to still exist, which it does not.
        exposedDB::GetHandles().release((*iterator)->handle);
        iterator = exposedDB::GetView().erase(iterator); // returns next iterator
    } else {
        (*iterator)->Process();
        ++iterator;
    }
}
    ProtoInfo::cycle += 1;
}

