#pragma once

#include <string>
#include <memory>
#include <functional>
#include <unordered_map>
#include <iostream>

// ---------------------------------------------------------------------------
// Reflection guard: keeps IntelliSense from drowning in red
// ---------------------------------------------------------------------------
//
// std::meta reflection is GCC-only right now. GCC defines __cpp_impl_reflection
// when -freflection is passed; Clang (22.1.8 here) does not implement it at all
// and does not even accept -freflection as an argument.
//
// That matters because VS Code's IntelliSense is Clang-based and parses your
// files independently of the real build. Without this guard it reports three
// errors that are NOT real:
//
//     No member named 'meta' in namespace 'std'            <- <meta> missing
//     No member named 'define_static_string' in namespace 'std'
//     Block pointer to non-function type is invalid        <- it reads ^^ as
//                                                            Objective-C blocks
//
// The code still compiles under GCC, but the editor is unusable. So the
// reflection path is compiled ONLY when the compiler actually supports it, and
// a placeholder is used otherwise. The guard tests the COMPILER, not the
// editor - so the real build is unaffected and IntelliSense sees valid C++.
//
// Under IntelliSense every class registers under the name "UNKNOWN". That is
// fine: IntelliSense never runs the engine, it only parses. Navigation,
// completion and error checking all work normally.
#if defined(__cpp_impl_reflection)
    #include <meta>
    #define PRIME_HAS_REFLECTION 1
#else
    #define PRIME_HAS_REFLECTION 0
#endif

#include "../Exposed/Exposed.hpp"

// registerType<T>() and the runtime type table. Autoject calls it from its
// static initialiser, so the include has to come before the template.
//
// No cycle: Reflection.hpp includes only <cstddef>, <string>, <vector> (and
// <meta> when reflection is available). It does not include Exposed or
// Registry.
#include "Reflection.hpp"

// The class database: name -> factory. RequestCreate() looks a class up here
// by name and makes one.
//
// Why a function-local static rather than a global: it is constructed on first
// use, so there is no static-initialisation-order problem. If this were a
// namespace-scope global, some other translation unit's static constructor
// could try to register into it before it was constructed.
struct exposedDB {
    static std::unordered_map<std::string, std::function<std::unique_ptr<Exposed>()>>& GetData() {
        static std::unordered_map<std::string, std::function<std::unique_ptr<Exposed>()>> data;
        return data;
    }

    // There used to be a GetView() here: a second vector of unique_ptr holding
    // every live object. Once PRuntime owned the tree, that became a second
    // owner of the same objects - deleting through the tree left dangling
    // pointers in the view and crashed on next access. The tree is now the
    // single owner, so the view is gone. Iterate the tree instead:
    //     GetRoot().getChildren()
};

// ---------------------------------------------------------------------------
// Autoject: the registration mixin
// ---------------------------------------------------------------------------
//
// A "mixin" is a class you inherit from to gain a behaviour, without gaining
// any of its data or becoming "a kind of" it. Autoject contributes exactly one
// thing: registering Self in the class database at startup.
//
// It is a MIXIN and NOT a base of Exposed, and that distinction is load
// bearing. If Autoject derived from Exposed, then
//
//     class Player : public Autoject<Player>, public Character { }
//
// would contain TWO Exposed subobjects (one via Autoject, one via Character),
// and every `Exposed*` conversion would be ambiguous - a compile error, tested
// and confirmed. By not deriving Exposed, Autoject adds no hierarchy at all,
// so the real parent below it is the only source of Exposed.
//
// Why CRTP (Self as a template parameter): reflection needs a compile-time
// entity. `std::meta::identifier_of(^^Self)` reads Self's name at compile time
// and `std::make_unique<Self>()` constructs exactly the right type. Self must
// be the plain class name (not a template-id - `^^CameraT<>` throws
// "reflection with has_identifier false").
//
// Why the registration happens in the CONSTRUCTOR rather than a static
// member: a static member's initialiser might not run unless something
// references it (a well-known ODR-use trap). Touching it from the constructor
// guarantees it initialises the first time any Self is constructed - which is
// always before RequestCreate needs it.
template <typename Self>
class Autoject {
    public:
        Autoject() { (void)&registered; }

    private:
        static inline const bool registered = []{
        #if PRIME_HAS_REFLECTION
            // Real build (GCC with -freflection): read the class's own name
            // from the compiler. consteval-only, so it must be static constexpr.
            static constexpr const char* nm =
                std::define_static_string(std::meta::identifier_of(^^Self));
        #else
            // IntelliSense path (Clang, no reflection): a placeholder. The
            // editor never runs the engine, so the name is irrelevant - what
            // matters is that the file parses without red squiggles.
            const char* nm = "UNKNOWN";
        #endif

            exposedDB::GetData()[nm] = []() -> std::unique_ptr<Exposed> {
                return std::make_unique<Self>();
            };

            // Reflect this class's data members into the runtime type table.
            //
            // This is the "deferred" registration the Reflection.hpp header
            // talks about: it runs from a static initialiser, which is AFTER
            // Self is a complete type - so ^^Self is legal here even though it
            // would throw from inside Self's own body.
            //
            // It rides along with the class registration above, so there is no
            // extra syntax in user code: writing PrimeExposed(Player) registers
            // both the factory AND the fields.
            registerType<Self>();

            Prime::log("Register", nullptr, "Registering Class '%s'", nm);
            return true;
        }();
};

// Same mixin without the startup log line, for internal classes that would
// otherwise clutter the log every run.
template <typename Self>
class AutojectQuiet {
    public:
        AutojectQuiet() { (void)&registered; }

    private:
        static inline const bool registered = []{
        #if PRIME_HAS_REFLECTION
            // Real build (GCC with -freflection): read the class's own name
            // from the compiler. consteval-only, so it must be static constexpr.
            static constexpr const char* nm =
                std::define_static_string(std::meta::identifier_of(^^Self));
        #else
            // IntelliSense path (Clang, no reflection): a placeholder. The
            // editor never runs the engine, so the name is irrelevant - what
            // matters is that the file parses without red squiggles.
            const char* nm = "UNKNOWN";
        #endif

            exposedDB::GetData()[nm] = []() -> std::unique_ptr<Exposed> {
                return std::make_unique<Self>();
            };

            // Quiet about the log line, not about reflection: a class's fields
            // are registered the same way whether or not it announces itself.
            registerType<Self>();

            return true;
        }();
};

// ---------------------------------------------------------------------------
// PrimeExposed: replaces the `class` keyword
// ---------------------------------------------------------------------------
//
// The point of this macro is that you stop writing `class` for engine types:
//
//     PrimeExposed(Camera, VisualInstance3D) {
//         public:
//             ...
//     };
//
//     PrimeExposed(Player, Character) {
//         public:
//             ...
//     };
//
// and the class is registered in the database automatically, so
// RequestCreate("Camera", "...") just works.
//
// What it expands to, for PrimeExposed(Camera, VisualInstance3D):
//
//     class Camera : public Autoject<Camera>, public VisualInstance3D
//
// Two bases, and both are needed:
//   - Autoject<Camera>  - the registration mixin (adds no hierarchy)
//   - VisualInstance3D  - the real parent, which supplies Exposed and draw()
//
// The parent is optional. Omitting it defaults to Exposed:
//
//     PrimeExposed(Camera) { ... }   ->  class Camera : Autoject<Camera>, Exposed
//
// Why this needs CRTP where the in-class variant did not: because the macro
// supplies the class HEADER, the macro must name the class inside its own
// bases, before the class body exists. `Autoject<Camera>` refers to Camera
// while Camera is still incomplete - legal, because Autoject only uses Self in
// a static initialiser that runs after the type is complete.
//
// Macro mechanics, briefly:
//   AUTOJECT_FIRST(first,...) - the first variadic argument.
//   PRIME_PARENT(...)        - that first argument, or `Exposed` when empty
//                              (__VA_OPT__ supplies the comma only when there
//                              ARE arguments).
//
// There is deliberately NO token pasting here. The mixin is ALWAYS Autoject;
// only the parent varies. An earlier version pasted the mixin name together
// from the argument list, which (a) pasting 'Autoject' with '<' is not a valid
// preprocessing token, and (b) made PRIME_MIXIN resolve to the PARENT when one
// was supplied. Both bugs vanish once the mixin name is a constant.
#define AUTOJECT_FIRST(first, ...) first

#define PRIME_MIXIN Autoject
#define PRIME_MIXIN_QUIET AutojectQuiet

#define PRIME_PARENT(...) \
    AUTOJECT_FIRST(__VA_ARGS__ __VA_OPT__(,) Exposed)

#define PrimeExposed(Name, ...) \
    class Name \
        : public PRIME_MIXIN<Name> \
        , public PRIME_PARENT(__VA_ARGS__)

// The quiet variant: same shape, registers without logging.
#define PrimeExposedQuiet(Name, ...) \
    class Name \
        : public PRIME_MIXIN_QUIET<Name> \
        , public PRIME_PARENT(__VA_ARGS__)
