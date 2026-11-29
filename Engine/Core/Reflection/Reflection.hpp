#pragma once

#include <any>
#include <array>
#include <cstddef>
#include <meta>
#include <span>
#include <stdexcept>
#include <string_view>
#include <type_traits>
#include <typeindex>
#include <utility>
#include <vector>

namespace Prime::Reflection {

    enum class ReflectionType {
        Property,
        Method
    };

    struct Field {
        std::string_view Name;
        ReflectionType kind;
        std::type_index type = typeid(void);
        std::span<const std::type_index> paramTypes;
        std::size_t offset = 0;
        std::size_t size = 0;

        // --- Type-Erased Function Pointers ---
        void* (*getPtr)(void* instance) = nullptr;
        std::any (*getAny)(const void* instance) = nullptr;
        void (*setAny)(void* instance, const std::any& value) = nullptr;
        std::any (*invoke)(void* instance, std::span<const std::any> args) = nullptr;

        // --- Non-Template Helpers (Implemented in Reflection.cpp) ---
        void* getRawPtr(void* instance, std::type_index expectedType) const;
        std::any invokeSpan(void* instance, std::span<const std::any> args) const;

        // --- Template Helpers (Must stay in .hpp) ---
        template <typename T>
        T& getAs(void* instance) const {
            return *static_cast<T*>(getRawPtr(instance, std::type_index(typeid(T))));
        }

        template <typename T>
        void setAs(void* instance, T&& value) const {
            using RawT = std::decay_t<T>;
            *static_cast<RawT*>(getRawPtr(instance, std::type_index(typeid(RawT)))) = std::forward<T>(value);
        }

        template <typename... Args>
        std::any call(void* instance, Args&&... args) const {
            if constexpr (sizeof...(Args) == 0) {
                return invokeSpan(instance, {});
            } else {
                std::array<std::any, sizeof...(Args)> packed{ std::any(std::forward<Args>(args))... };
                return invokeSpan(instance, packed);
            }
        }
    };

    // --- Compile-Time Reflection Templates (Must stay in .hpp) ---

    // True if a member of this name is already in the list.
    // Runtime, not consteval: the list is a vector built as the walk proceeds.
    inline bool hasField(const std::vector<Field>& outFields, std::string_view name) {
        for (const Field& f : outFields) {
            if (f.Name == name) return true;
        }
        return false;
    }

    // Prime keeps hierarchies SHALLOW as a development rule - not enforced.
    //
    // Why: every base is walked and reflected, so cost and collision risk both
    // grow with height. A tall chain means more inherited members to scan, more
    // chances for a derived member to hide a base one, and a Call() whose target
    // depends on where in the chain the name was declared. Depth 3-4 covers what
    // Prime actually needs (Exposed -> a category -> a concrete class, at most
    // one more for a reusable base). Past that, compose rather than inherit.
    template <typename Self>
    void reflectInto(std::vector<Field>& outFields) {
        constexpr auto ctx = std::meta::access_context::current();

        // ORDER MATTERS: SELF FIRST, BASES AFTER. findField returns the FIRST
        // match, so a derived member has to be pushed before the base member of
        // the same name - otherwise the base wins and Call("Process") invokes
        // through the base instead of the override. This was the duplicate
        // "Process" on every class: the base virtual and the override both
        // reflected, base first.

        // 1. Data Members (Properties)
        static constexpr auto data_members = std::define_static_array(
            std::meta::nonstatic_data_members_of(^^Self, ctx)
        );

        template for (constexpr auto mem : data_members) {
            using FieldType = [: std::meta::type_of(mem) :];

            outFields.push_back(Field{
                .Name = std::define_static_string(std::meta::identifier_of(mem)),
                .kind = ReflectionType::Property,
                .type = std::type_index(typeid(FieldType)),
                .paramTypes = {},
                .offset = std::meta::offset_of(mem).bytes,
                .size = sizeof(FieldType),
                .getPtr = [](void* inst) -> void* {
                    return &(static_cast<Self*>(inst)->[: mem :]);
                },
                .getAny = [](const void* inst) -> std::any {
                    if constexpr (std::is_copy_constructible_v<FieldType>) {
                        return std::any(static_cast<const Self*>(inst)->[: mem :]);
                    } else {
                        return {};
                    }
                },
                .setAny = [](void* inst, const std::any& val) {
                    if constexpr (std::is_copy_assignable_v<FieldType>) {
                        static_cast<Self*>(inst)->[: mem :] = std::any_cast<const FieldType&>(val);
                    }
                }
            });
        }

        // 2. Member Functions (Methods)
        static constexpr auto all_members = std::define_static_array(
            std::meta::members_of(^^Self, ctx)
        );

        // VIRTUALS ARE NOT REFLECTED. The engine already drives them: Run()
        // ticks Process() every frame and Create() calls OnReady() once. So a
        // Call("Process") would tick a second time on top of the loop's own -
        // the object would move twice as fast or render twice per frame. Leaving
        // them out means Call() is only for methods you invoke by hand.
        //
        // This is also why the derived-wins dedupe below matters less for them
        // than it looks: with virtuals excluded there is no Process() in the
        // table at all, base or derived.
        template for (constexpr auto fn : all_members) {
            if constexpr (std::meta::is_function(fn) &&
                          !std::meta::is_special_member_function(fn) &&
                          !std::meta::is_operator_function(fn) &&
                          !std::meta::is_virtual(fn) &&
                          std::meta::has_identifier(fn)) {

                using ReturnType = [: std::meta::return_type_of(fn) :];
                static constexpr auto param_types = std::define_static_array(
                    std::meta::parameters_of(std::meta::type_of(fn))
                );

                // Build static parameter type array for overload resolution/inspection
                static const auto paramTypeArray = []<std::size_t... Is>(std::index_sequence<Is...>) {
                    return std::array<std::type_index, sizeof...(Is)>{
                        std::type_index(typeid(std::decay_t<typename[: param_types[Is] :]>))...
                    };
                }(std::make_index_sequence<param_types.size()>{});

                outFields.push_back(Field{
                    .Name = std::define_static_string(std::meta::identifier_of(fn)),
                    .kind = ReflectionType::Method,
                    .type = std::type_index(typeid(ReturnType)),
                    .paramTypes = paramTypeArray,
                    .invoke = [](void* inst, std::span<const std::any> args) -> std::any {
                        if (args.size() != param_types.size()) {
                            throw std::invalid_argument("Argument count mismatch");
                        }

                        auto* obj = static_cast<Self*>(inst);

                        return [&]<std::size_t... Is>(std::index_sequence<Is...>) -> std::any {
                            if constexpr (std::is_void_v<ReturnType>) {
                                obj->[: fn :](
                                    std::any_cast<std::decay_t<typename[: param_types[Is] :]>>(args[Is])...
                                );
                                return {};
                            } else {
                                return std::any(obj->[: fn :](
                                    std::any_cast<std::decay_t<typename[: param_types[Is] :]>>(args[Is])...
                                ));
                            }
                        }(std::make_index_sequence<param_types.size()>{});
                    }
                });
            }
        }

        // 3. Base classes - LAST, and only what the derived class has not
        // already declared. A base member of a name the class already has is
        // HIDDEN by that member, so reflecting both would put two entries of one
        // name in the table and leave findField picking whichever came first.
        // Inherited members the class does NOT override are still reflected, so
        // a plain `class X : Exposed` behaves exactly as before.
        static constexpr auto bases = std::define_static_array(std::meta::bases_of(^^Self, ctx));
        template for (constexpr auto base : bases) {
            using BaseType = [: std::meta::type_of(base) :];
            if constexpr (!std::is_empty_v<BaseType>) {
                std::vector<Field> inherited;
                reflectInto<BaseType>(inherited);
                for (Field& f : inherited) {
                    if (!hasField(outFields, f.Name)) outFields.push_back(std::move(f));
                }
            }
        }
    }

    template <typename Self>
    std::vector<Field> reflectClass() {
        std::vector<Field> fields;
        reflectInto<Self>(fields);
        return fields;
    }

}
