
#include "Exposed.hpp"

#include "../Registry/Registry.hpp"
// For the handle table: Parent()/Children() resolve handles through Kinetic.
#include "../Kinetic/Kinetic.hpp"

namespace Prime::Kinetic {

    void Exposed::TriggerCall(std::string msg) {
        // The handle replaces the UUID in the log. An invalid handle (before
        // RequestCreate, or after release) prints "-" so it is obvious.
        if (handle.valid()) {
            // Using C++20/26 std::format (#include <format>):
            std::string tag = std::format("Exposed {} : {}.{}", name, handle.index, handle.generation);
            OS::IO::O::log("Kinetic", tag.c_str(), "%s", msg.c_str());


        } else {
            std::string tag = std::format("Exposed {} : -", name);
            OS::IO::O::log("Kinetic", tag.c_str(), "%s", msg.c_str());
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
        
    }

    // nullptr instead of throwing - a script looks a member up by name from a
    // data buffer, so an unknown name has to be a no-op, not an exception
    // unwinding through the VM.
    const Prime::Reflection::Field* Exposed::FindField(std::string_view memberName) const {
        const auto& info = Prime::Registry::DB::GetData().at(ClassName);
        return info.findField(memberName);
    }

    const Prime::Reflection::Field* Exposed::FindFieldOrThrow(std::string_view memberName) const {
        const auto* field = FindField(memberName);
        if (!field) {
            throw std::runtime_error("Reflected member not found");
        }
        return field;
    }

    // Resolve through the handle table, so a deleted parent or child comes back
    // as nullptr rather than a dangling pointer. A script then just skips it.
    Exposed* Exposed::Parent() const {
        if (!parent.valid()) return nullptr;
        return Prime::Kinetic::C::gI().GetHandles().resolve(parent);
    }

    std::vector<Exposed*> Exposed::Children() const {
        std::vector<Exposed*> out;
        out.reserve(children.size());
        for (Handle h : children) {
            if (Exposed* c = Prime::Kinetic::C::gI().GetHandles().resolve(h)) {
                out.push_back(c);
            }
        }
        return out;
    }

}