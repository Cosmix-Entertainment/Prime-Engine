#include "Kinetic.hpp"
#include "../Registry/Registry.hpp"
#include <utility>

namespace Prime::Kinetic {

    // --- HandleTable Implementation ---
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

    void HandleTable::clear() {
        slots.clear();
        freeSlots.clear();
    }

    // --- Kinetic Singleton Implementation ---
    Handle C::Create(std::string_view className, std::string name, Handle parent) {
        auto& db = Prime::Registry::DB::GetData();
        auto it = db.find(className);
        if (it == db.end() || !it->second.Create) {
            OS::IO::O::log("Kinetic", nullptr, "Failed to create unknown class '%.*s'",
                       static_cast<int>(className.size()), className.data());
            return Handle{};
        }

        std::unique_ptr<Exposed> instance = it->second.Create();
        Exposed* raw = instance.get();

        Handle h = handles.add(raw);
        raw->handle = h;
        raw->ClassName = it->second.Name;

        // LINK THE PARENT BOTH WAYS, before OnReady - a component created in
        // OnReady needs to be able to walk up from its owner, and a child
        // needs its parent's world matrix from the first frame.
        //
        // Resolved, not trusted: a stale parent handle is a top-level object
        // rather than a link to freed memory.
        if (parent.valid()) {
            if (Exposed* p = handles.resolve(parent)) {
                raw->parent = parent;
                p->children.push_back(h);
            }
        }

        if (!name.empty()) {
            // "name", lowercase - the PROPERTY NAME is the identifier of the
            // reflected member (Exposed::name), not the Field struct's capital-N
            // member. Field::Name is the struct field; the string it holds is
            // "name". SetProperty("Name") threw "Reflected member not found".
            raw->SetProperty("name", std::move(name));
        }

        tree.push_back(std::move(instance));
        raw->OnReady();

        return h;
    }

    bool C::Initialize() {
        Running = true;
        return true;
    }

    void C::Run() {
        if (!Running) return;

        // Index-based loop: safe even if an object's Process() calls Create() and reallocates `tree`
        for (std::size_t i = 0; i < tree.size(); ) {
            if (tree[i]->queue_deletion) {
                // Release BEFORE erase: destructor runs during erase, so handle
                // must be invalidated first.
                handles.release(tree[i]->handle);
                tree.erase(tree.begin() + static_cast<std::ptrdiff_t>(i));
            } else {
                tree[i]->Process();
                ++i;
            }
        }
    }

    void C::Deinitialize() {
        Running = false;
        handles.clear();
        tree.clear();
    }

}
