
#pragma once

#include <cstdint>

namespace Prime::Kinetic {
    struct Handle {
        uint32_t index = 0;
        uint32_t generation = 0;
        bool valid() const { return generation != 0; }
    };
}