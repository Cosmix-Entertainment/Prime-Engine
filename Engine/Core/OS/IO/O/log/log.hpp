
#pragma once

#include "../../I/Time/time.hpp"

namespace Prime::OS::IO::O {

    [[gnu::format(printf, 3, 4)]]
    void log(const char* where, const char* who, const char* msg, ...);

}