
#include "Exposed.hpp"

#include "../Registry/Registry.hpp"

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

    const Prime::Reflection::Field* Exposed::FindFieldOrThrow(std::string_view memberName) const {
        const auto& info = Prime::Registry::DB::GetData().at(ClassName);
        const auto* field = info.findField(memberName);
        if (!field) {
            throw std::runtime_error("Reflected member not found");
        }
        return field;
    }

}