
#include "log.hpp"

#include <cstdio>
#include <cstdarg>

namespace Prime::OS::IO::O {

void log(const char* where, const char* who, const char* msg, ...) {

        std::printf("[%s] ", Prime::OS::IO::I::LongNow().c_str());
        std::printf("[%s] ", where);

        if (who != nullptr && who[0] != '\0') {
            std::printf("[%s] ", who);
        }

        std::printf("[");
        std::va_list args;
        va_start(args, msg);
        std::vprintf(msg, args);
        va_end(args);
        std::printf("]");

        std::printf("\n");

        std::fflush(stdout);
    }
}