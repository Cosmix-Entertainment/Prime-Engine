#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "../Types/Variant.hpp"

// ===========================================================================
// Engine/Core/Registry/Reflection.hpp - turning a class into runtime-readable data
// ===========================================================================
//
// WHY THIS EXISTS
// ---------------
// The engine wants to bind one Exposed's property to another's. To do that it
// must know, at runtime, what fields a class has and where they sit in the
// object. C++26 gives us that at compile time via std::meta; this file is the
// bridge from compile time to runtime.
//
// THE CENTRAL CONSTRAINT: std::meta::info NEVER REACHES RUNTIME
// -----------------------------------------------------------
// std::meta::info is a consteval-only type in GCC 16 (the P2996 conformance
// notes confirm GCC implements "consteval-only types" rather than the draft's
// "consteval-only values"). That has a sharp consequence: putting an `info`
// inside a runtime container makes THE WHOLE CONTAINER consteval-only. So
//
//     std::vector<FieldInfo> v;   // FieldInfo holding an info
//     v.push_back({..., ^^int});  // error: consteval-only variable
//
// does not compile - not a warning, a hard error at the declaration of `v`.
//
// Therefore every field of FieldInfo is PLAIN DATA. All reflection happens at
// compile time and is converted to const char* / size_t before anything is
// stored. The runtime never sees an `info`.
//
// THE GCC 16 BUG AND ITS DOCUMENTED FIX
// ------------------------------------
// The obvious way to enumerate members is:
//
//     for (auto m : std::meta::nonstatic_data_members_of(^^T, ctx))
//
// That fails on GCC 16 with
//
//     'nonstatic_data_members_of(...)' is not a constant expression
//     because it refers to a result of 'operator new'
//
// members_of returns std::vector<info>; the vector is destroyed before the
// constant expression ends, so it cannot BE the whole expression. This is a
// known, widespread GCC 16 problem (the same error hits enumerators_of and
// members_of on namespaces).
//
// The fix is std::define_static_array, which promotes the range to static
// storage duration so it outlives the expression:
//
//     constexpr auto members = std::define_static_array(
//         std::meta::nonstatic_data_members_of(^^T, ctx));
//     template for (constexpr auto& m : auto(members)) { ... }
//
// That is the shape used below, and it is why this file exists at all: without
// it, enumeration is impossible and every class would need a hand-written
// member list.
//
// WHY REGISTRATION MUST BE DEFERRED UNTIL AFTER THE CLASS BODY
// ------------------------------------------------------------
// A class cannot reflect itself from inside its own body - it is incomplete
// while the body is being parsed:
//
//     struct Player {
//         static inline const bool r = []{
//             std::meta::nonstatic_data_members_of(^^Player, ...);  // throws
//         }();                                            // "not a complete class type"
//     };
//
// So registration is a separate template function instantiated AFTER the
// closing brace. PrimeExposed emits that call; see Registry.hpp.

// What kind of value a field holds.
//
// WHY A TAG RATHER THAN THE REAL TYPE: std::meta::info cannot exist at runtime
// (see the header comment), so the compiler-known type has to be reduced to a
// small enum at compile time. This enum is what binding switches on: it lets a
// binding refuse "float to Vec3" instead of copying the wrong bytes.
//
// The numeric values MATCH the alternative indices of Variant in Variant.hpp.
// That is deliberate: it means converting a field to a Variant is a direct
// index comparison, not a lookup table that can drift. If a type is added to
// one, it must be added to the other.
enum class FieldType : unsigned char {
    Empty   = 0,   // std::monostate - also "unknown type"
    Int     = 1,
    Float   = 2,
    Bool    = 3,
    String  = 4,
    Vec3    = 5,
    Mat4    = 6,
    Handle  = 7,
    Vec2    = 8,   // 2D pair - a UV, or a 2D position
};


// One reflected data member. Every field is plain data on purpose - see the
// header comment about consteval-only types.
struct FieldInfo {
    // The member's name, e.g. "health". Points at static storage produced by
    // define_static_string, so it is safe to keep for the life of the program.
    const char* name = nullptr;

    // Byte offset of this member within its class. Valid once the class is
    // complete, which is why registration is deferred.
    size_t offset = 0;

    // sizeof this member.
    size_t size = 0;

    // Which of the Variant alternatives this member's type maps onto.
    FieldType type = FieldType::Empty;
};

// Everything reflection knows about one type.
struct TypeInfo {
    // The class's own name, e.g. "Player".
    const char* name = nullptr;

    // Its reflected data members, in declaration order.
    std::vector<FieldInfo> fields;
};

// ---------------------------------------------------------------------------
// The runtime table
// ---------------------------------------------------------------------------
//
// Keyed by the class name. A function-local static, so it is constructed on
// first use and there is no static-initialisation-order problem - the same
// reasoning as exposedDB::GetData() and GetRoot().

// All registered type info.
std::vector<TypeInfo>& typeRegistry();

// Look up one type's info by name. Returns nullptr when the type was never
// registered (or when built without reflection support).
const TypeInfo* findType(const char* name);

// ---------------------------------------------------------------------------
// Registration
// ---------------------------------------------------------------------------
//
// registerType<T>() reflects T and appends a TypeInfo to the registry. It MUST
// be called after T is complete - i.e. after the closing brace of its
// definition. Calling it inside the class body fails with
// "not a complete class type".
//
// With reflection available this enumerates the members automatically, so
// there is no hand-maintained list to drift out of step with the class.
//
// Without reflection (Clang / IntelliSense) it registers only the type name,
// with no fields. The editor never runs the engine, so that is enough to keep
// the file parsing cleanly.

#if defined(__cpp_impl_reflection)

// Include <meta> here rather than in every user of this header. Note this file
// deliberately does NOT include Registry.hpp (that would pull in Exposed and
// eventually cycle back), so the compiler test is repeated with the same macro
// GCC defines for -freflection.
    #include <meta>

// Map a reflected type onto a FieldType tag, AT COMPILE TIME.
//
// std::meta::is_same_type compares two reflections; the if-constexpr chain is
// resolved during compilation, so the result stored in FieldInfo is a plain
// enum value by runtime. This is the step that makes binding type-safe: without
// it, a float field and a Vec3 field would both just be "some bytes at an
// offset", and a mismatched write would corrupt silently.
//
// Anything not listed returns Empty, which binding treats as "cannot bind".
// That is the honest answer for a type the engine does not know how to carry.
//
// This lives INSIDE the reflection guard because it needs <meta>. Putting it
// above the include was a real bug: the template referred to std::meta::info
// before the header that declares it had been seen.
template <std::meta::info T>
consteval FieldType classify() {
    if constexpr (std::meta::is_same_type(T, ^^int))              return FieldType::Int;
    else if constexpr (std::meta::is_same_type(T, ^^float))       return FieldType::Float;
    else if constexpr (std::meta::is_same_type(T, ^^bool))        return FieldType::Bool;
    else if constexpr (std::meta::is_same_type(T, ^^std::string)) return FieldType::String;
    else if constexpr (std::meta::is_same_type(T, ^^Vec3))        return FieldType::Vec3;
    else if constexpr (std::meta::is_same_type(T, ^^Mat4))        return FieldType::Mat4;
    else if constexpr (std::meta::is_same_type(T, ^^Handle))      return FieldType::Handle;
    else if constexpr (std::meta::is_same_type(T, ^^Vec2))        return FieldType::Vec2;
    else return FieldType::Empty;
}

template <typename T>
void registerType() {
    // STEP 1: promote the member list to static storage.
    //
    // nonstatic_data_members_of returns a std::vector<info>, which cannot be
    // the whole of a constant expression (its allocation is released before
    // the expression ends). define_static_array copies it into static storage
    // so it survives, and returns a std::span over that storage.
    constexpr auto members = std::define_static_array(
        std::meta::nonstatic_data_members_of(
            ^^T, std::meta::access_context::unchecked()));

    // STEP 2: the type's own name, promoted to static storage as well.
    constexpr const char* typeName =
        std::define_static_string(std::meta::identifier_of(^^T));

    TypeInfo info;
    info.name = typeName;

    // STEP 3: this class's own data members FIRST.
    //
    // Order matters. If a derived class declares a member with the same name as
    // an inherited one (InputMouseMovement::value is a Vec3, shadowing
    // InputSensor::value which is a bool), the derived one must win. Field
    // lookup is a linear scan that returns the FIRST match, so own members go
    // in before inherited ones.
    //
    // template for is the compile-time loop: it unrolls the body once per
    // member, so every std::meta call below happens during compilation and the
    // results are plain numbers and pointers by the time they are stored.
    template for (constexpr auto& m : auto(members)) {
        // Skip anything that is not a non-static data member - functions,
        // static members, typedefs. The enumeration returns all of them.
        if constexpr (std::meta::is_nonstatic_data_member(m)) {
            // Skip members with no identifier (unnamed bit-fields, anonymous
            // unions). identifier_of would throw on those.
            if constexpr (std::meta::has_identifier(m)) {
                FieldInfo field;
                field.name = std::define_static_string(
                    std::meta::identifier_of(m));
                field.offset = std::meta::offset_of(m).bytes;
                field.size = std::meta::size_of(m);

                // Reduce the member's compile-time type to a runtime tag.
                // type_of(m) is the reflection of the member's declared type;
                // classify<> resolves it to an enum during compilation.
                field.type = classify<std::meta::type_of(m)>();

                info.fields.push_back(field);
            }
        }
    }

    // STEP 4: inherited data members.
    //
    // nonstatic_data_members_of returns ONLY the class's own members - a
    // derived class's inherited fields are invisible to it. That matters here:
    // InputKeySensorW inherits `value` from InputSensor, and without this step
    // its reflection would report zero fields, so binding could not reach
    // `value` at all. Verified: without this, InputKeySensorW fields=0.
    //
    // So walk every direct base, add its fields with the base's offset added,
    // and recurse - which picks up grandparent bases too. The offsets are the
    // real ones, because offset_of(base) inside the derived class is where that
    // subobject actually lives, and a member's offset within it is relative to
    // the subobject.
    collectBaseFields<T>(info);

    typeRegistry().push_back(std::move(info));
}

// Walk the bases of T, adding every inherited data member to `info`.
//
// WHY THE OFFSET IS A TEMPLATE PARAMETER, NOT A FUNCTION ARGUMENT
// --------------------------------------------------------------
// std::meta::offset_of is consteval: it must be evaluated during compilation.
// A function parameter is a runtime value, so `offset_of(m) + baseOffset` is
// rejected with "'baseOffset' is not a constant expression". Making it a
// template parameter puts it back in the constant domain, where offset_of
// belongs.
//
// WHY THE TYPE IS A CONCRETE TEMPLATE PARAMETER, NOT std::meta::info
// -----------------------------------------------------------------
// Calling nonstatic_data_members_of on an info that came from bases_of throws
// "not a complete class type" - the compiler does not treat that info as a
// complete type inside a template. Passing the base as a real TYPE parameter
// (spliced in with [:baseType:]) works, because then ^^T names a type the
// compiler has already completed.
template <typename T, size_t BaseOffset = 0>
void collectBaseFields(TypeInfo& info) {
    constexpr auto bases = std::define_static_array(
        std::meta::bases_of(^^T, std::meta::access_context::unchecked()));

    template for (constexpr auto& b : auto(bases)) {
        // Where this base subobject starts inside T, plus wherever T itself
        // started inside its own parent.
        constexpr size_t offset = BaseOffset + (size_t)std::meta::offset_of(b).bytes;

        // The base's own members, at their real offsets.
        constexpr std::meta::info baseType = std::meta::type_of(b);
        collectMembersOf<typename [:baseType:], offset>(info);

        // And ITS bases, in case of a deeper chain.
        collectBaseFields<typename [:baseType:], offset>(info);
    }
}

// Add the direct data members of T to `info`, offset by BaseOffset.
template <typename T, size_t BaseOffset = 0>
void collectMembersOf(TypeInfo& info) {
    // Exposed is the object system's own base - name, handle, children, parent,
    // deletion flags, event mask. None of that is a property of the node's
    // KIND, and binding to `children` or `listeningMask` would be meaningless.
    // So its internals are not reflected into any subclass's field list.
    //
    // The node's OWN fields are unaffected: this only filters the base.
    if constexpr (std::meta::is_same_type(^^T, ^^Exposed)) return;

    constexpr auto members = std::define_static_array(
        std::meta::nonstatic_data_members_of(^^T, std::meta::access_context::unchecked()));

    template for (constexpr auto& m : auto(members)) {
        if constexpr (std::meta::is_nonstatic_data_member(m)) {
            if constexpr (std::meta::has_identifier(m)) {
                FieldInfo field;
                field.name = std::define_static_string(
                    std::meta::identifier_of(m));
                field.offset = BaseOffset + std::meta::offset_of(m).bytes;
                field.size = std::meta::size_of(m);
                field.type = classify<std::meta::type_of(m)>();
                info.fields.push_back(field);
            }
        }
    }
}

#else

// IntelliSense path. Registers the type name only. Uses a placeholder because
// there is no reflection to read the real name with; the editor never runs the
// engine, so the value does not matter - what matters is that the code parses.
template <typename T>
void registerType() {
    TypeInfo info;
    info.name = "UNKNOWN";
    typeRegistry().push_back(std::move(info));
}

#endif

// ---------------------------------------------------------------------------
// Access helpers
// ---------------------------------------------------------------------------
//
// These take a byte offset and a FieldInfo, and read or write the member.
//
// WHY THEY ARE TEMPLATED ON T AND NOT ON FieldType
// ------------------------------------------------
// A byte copy is only correct for TRIVIALLY COPYABLE types (int, float, bool,
// Vec3, Mat4, Handle). For a std::string it is a disaster: the copy and the
// original end up owning the same heap buffer, and the first destructor to run
// frees it out from under the other. Measured, not theorised:
//
//     free(): double free detected in tcache 2
//
// So the access helpers must use a REAL typed reference to the member, not a
// memcpy. Templating on T is what gives the compiler the member's actual type,
// so std::string is copied by its own copy constructor and everything else
// falls through to the trivial path.
//
// The FieldType tag is what the CALLER checks first, to refuse a mismatched
// binding before any bytes are touched. These helpers assume the caller has
// already established that T matches the field.

// Read a T at a known byte offset inside an object.
//
// Uses a typed reference: `*(T*)(base + offset)`. That is exactly how the member
// itself would be accessed, so std::string copies correctly and the trivial
// types cost the same as a memcpy.
//
// Taking a raw offset rather than a FieldInfo is what lets the hot path stay
// free of lookups: a caller that has already resolved the offset (see Binding)
// pays nothing to come back here.
template <typename T>
T readAt(const void* object, size_t offset) {
    const unsigned char* base = static_cast<const unsigned char*>(object);
    return *reinterpret_cast<const T*>(base + offset);
}

// Write a T at a known byte offset inside an object.
//
// Assignment, not memcpy - same reasoning as readAt. Assigning a std::string
// releases the member's old buffer and copies the new one correctly.
template <typename T>
void writeAt(void* object, size_t offset, const T& value) {
    unsigned char* base = static_cast<unsigned char*>(object);
    *reinterpret_cast<T*>(base + offset) = value;
}

// Convenience wrappers for callers that still have a FieldInfo in hand.
template <typename T>
T readField(const void* object, const FieldInfo& field) {
    return readAt<T>(object, field.offset);
}

template <typename T>
void writeField(void* object, const FieldInfo& field, const T& value) {
    writeAt<T>(object, field.offset, value);
}
