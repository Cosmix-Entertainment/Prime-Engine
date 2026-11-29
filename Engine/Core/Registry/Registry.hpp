
#pragma once

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <meta>
#include "../Reflection/Reflection.hpp"

#include "../OS/IO/O/log/log.hpp"

namespace Prime::Kinetic {
    class Exposed;
}

namespace Prime::Registry {
    

    struct DataClass {
        std::string_view Name;
        std::function<std::unique_ptr<Kinetic::Exposed>()> Create;
        std::vector<Prime::Reflection::Field> fields;

        const Prime::Reflection::Field* findField(std::string_view fieldName) const;

    };

    struct DB {
        static std::unordered_map<std::string_view, DataClass>& GetData();
    };


    void Shutdown();


    template<typename Self>
    class Autoject {
        public:
            Autoject() { (void)&registered;}
        private:
            static inline const bool registered = [] {
                static constexpr const char* nm =
                    std::define_static_string(std::meta::identifier_of(^^Self));

                DB::GetData()[nm] = DataClass{
                    .Name = nm,
                    .Create = []() -> std::unique_ptr<Kinetic::Exposed> {
                        return std::make_unique<Self>();
                    },
                    .fields = Prime::Reflection::reflectClass<Self>()
                };

                OS::IO::O::log("Registry", "Autoject Register", "Registering Class '%s'", nm);
                return true;
            }();

    };
}

#define AUTOJECT_FIRST(first, ...) first

#define PRIME_MIXIN Prime::Registry::Autoject

#define PRIME_PARENT(...) \
    AUTOJECT_FIRST(__VA_ARGS__ __VA_OPT__(,) Exposed)

#define PrimeExposed(Name, ...) \
    class Name \
        : public PRIME_MIXIN<Name> \
        , public PRIME_PARENT(__VA_ARGS__)
