#pragma once

#include <string>
#include <variant>

#include "../Exposed/subsystems/Handle.hpp"

// ===========================================================================
// Engine/Core/Types/Variant.hpp - one value that can be any of the engine's types
// ===========================================================================
//
// WHY THIS EXISTS
// ---------------
// Binding one node's property to another's needs to carry a value whose type
// is not known until runtime. A field can be an int, a float, a bool, a string,
// a Vec3 or a Mat4 - and the binding code cannot be templated on all of them,
// because the types are decided by reflection at runtime, not by the call site.
//
// A Variant is the honest answer: one type that can hold any of them, with the
// current alternative discoverable at runtime.
//
// WHY std::variant AND NOT A HAND-WRITTEN TAGGED UNION
// ---------------------------------------------------
// std::variant already IS a tagged union, and it handles the parts that are
// easy to get wrong by hand:
//   - correct copy/move for non-trivial alternatives like std::string
//   - correct destruction of whichever alternative is active
//   - std::visit, which forces every case to be handled
//   - holds_alternative / get, which throw rather than silently misread
// Writing that by hand means reimplementing it, worse.
//
// WHY std::monostate COMES FIRST
// ------------------------------
// A default-constructed Variant should mean "holds nothing", not "holds int 0".
// With monostate first, that is true by construction: a fresh Variant reports
// holds_alternative<std::monostate>(), which is unambiguous. Reading a Variant
// therefore starts with "is it empty?", which is the honest question - the same
// reasoning as nullptr meaning "no camera" in FrameContext.
//
// WHY Handle IS AN ALTERNATIVE
// ----------------------------
// Binding can reference another NODE, not just a value. A raw Exposed* would
// dangle the moment that node is deleted. A Handle cannot: it resolves through
// the runtime's table, and returns nullptr once the node is gone. So a Variant
// holding a Handle is safe across deletion, which is exactly the property a
// binding needs. See Handle.hpp for why the generation counter makes this work.
//
// WHAT IS DELIBERATELY NOT HERE
// -----------------------------
// No arbitrary user types. The alternatives are the engine's own value types,
// fixed at compile time. Adding a type means editing this file, which is a
// feature: a Variant that can hold anything is a Variant whose behaviour you
// cannot reason about. If a new type is needed, it should be added here
// deliberately, with its FieldType tag in Reflection.hpp.

// Mat4 is only forward-declared here to keep this header light; the full
// definition lives in Core/Math/math.h. A Variant needs the COMPLETE type to
// instantiate, so this header cannot avoid including it. math.h is a plain
// header with no engine dependencies, so including it here is harmless.
#include "../Math/math.h"

// The set of types a Variant can hold.
//
// Order matters only for monostate (must be first, see above) and for the
// index values, which FieldType in Reflection.hpp maps onto. Keep them in step.
using Variant = std::variant<
    std::monostate,   // 0: empty
    int,              // 1
    float,            // 2
    bool,             // 3
    std::string,      // 4
    Vec3,             // 5
    Mat4,             // 6
    Handle,           // 7: reference to another node
    Vec2              // 8: 2D pair - a UV, or a 2D position
>;

// True when the Variant holds nothing. The normal first question to ask.
inline bool isVariantEmpty(const Variant& v) {
    return std::holds_alternative<std::monostate>(v);
}

// A short description of what the Variant currently holds, for log lines and
// error messages. Naming the active alternative is what makes a failed binding
// diagnosable: "expected float, got Vec3" rather than "binding failed".
inline const char* variantTypeName(const Variant& v) {
    switch (v.index()) {
        case 0: return "empty";
        case 1: return "int";
        case 2: return "float";
        case 3: return "bool";
        case 4: return "string";
        case 5: return "Vec3";
        case 6: return "Mat4";
        case 7: return "Handle";
        case 8: return "Vec2";
        default: return "unknown";
    }
}

// Read the Variant as a float, accepting int and bool by conversion.
//
// WHY CONVERSION IS ALLOWED FOR NUMBERS ONLY: binding an int field to a float
// field is meaningful and lossless enough to be useful. Binding a Vec3 to a
// float is not - it would silently pick one component. So numeric widening is
// permitted and everything else returns false rather than guessing.
inline bool variantAsFloat(const Variant& v, float& out) {
    if (std::holds_alternative<float>(v))  { out = std::get<float>(v);  return true; }
    if (std::holds_alternative<int>(v))    { out = (float)std::get<int>(v); return true; }
    if (std::holds_alternative<bool>(v))   { out = std::get<bool>(v) ? 1.0f : 0.0f; return true; }
    return false;
}

// Read the Variant as an int, accepting float by truncation and bool by 0/1.
inline bool variantAsInt(const Variant& v, int& out) {
    if (std::holds_alternative<int>(v))    { out = std::get<int>(v); return true; }
    if (std::holds_alternative<float>(v))  { out = (int)std::get<float>(v); return true; }
    if (std::holds_alternative<bool>(v))   { out = std::get<bool>(v) ? 1 : 0; return true; }
    return false;
}
