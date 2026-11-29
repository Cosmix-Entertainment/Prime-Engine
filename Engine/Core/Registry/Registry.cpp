
#include "Registry.hpp"


namespace Prime::Registry {

    const Prime::Reflection::Field* DataClass::findField(std::string_view fieldName) const {
        for (const auto& f : fields) {
            if (f.Name == fieldName) {
                return &f;
            }
        }
        return nullptr;
    }

    std::unordered_map<std::string_view, DataClass>& DB::GetData() {
        static std::unordered_map<std::string_view, DataClass> data;
        return data;
    }

    void Shutdown() {
        auto& data = DB::GetData();
        for (auto it = data.begin(); it != data.end(); ) {
            OS::IO::O::log("Registry", "Shutdown", "Unregistering '%.*s'", static_cast<int>(it->first.size()), it->first.data());
            it = data.erase(it);
        }
    }

}
