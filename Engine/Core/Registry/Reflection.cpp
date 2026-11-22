#include "Reflection.hpp"

#include <cstring>

// The runtime half of reflection. Everything in here works on plain data -
// there is no std::meta anywhere, because std::meta::info is consteval-only and
// cannot exist at runtime (see the header comment).
//
// The heavy lifting all happens in registerType<T>(), which is a template and
// therefore lives in the header. This file is the storage those templates write
// into.

// The table of registered types.
//
// A function-local static rather than a namespace-scope global: it is
// constructed on first use, so there is no static-initialisation-order problem.
// If this were a global, some other translation unit's static constructor could
// try to register into it before it was constructed - and registration happens
// at static-init time, which is exactly when that trap bites.
std::vector<TypeInfo>& typeRegistry() {
    static std::vector<TypeInfo> registry;
    return registry;
}

const TypeInfo* findType(const char* name) {
    if (name == nullptr) return nullptr;

    // Linear scan. The registry is small (one entry per engine class) and
    // lookups are not in the per-frame hot path, so an index would be
    // premature. Revisit if binding ever queries this per node per frame.
    for (const TypeInfo& info : typeRegistry()) {
        if (info.name != nullptr && std::strcmp(info.name, name) == 0) {
            return &info;
        }
    }
    return nullptr;
}
