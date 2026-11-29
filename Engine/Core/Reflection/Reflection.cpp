#include "Reflection.hpp"

namespace Prime::Reflection {

    void* Field::getRawPtr(void* instance, std::type_index expectedType) const {
        if (kind != ReflectionType::Property || !getPtr || type != expectedType) {
            throw std::bad_cast();
        }
        return getPtr(instance);
    }

    std::any Field::invokeSpan(void* instance, std::span<const std::any> args) const {
        if (kind != ReflectionType::Method || !invoke) {
            throw std::runtime_error("Field is not a callable method");
        }
        return invoke(instance, args);
    }

}
