
#include "time.hpp"

#include <chrono>
#include <ctime>
#include <iomanip>
#include <sstream>

namespace Prime::OS::IO::I {

    std::string LongNow() {
        auto now = std::chrono::system_clock::now();
        auto time = std::chrono::system_clock::to_time_t(now);
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()) % 1000;
        
        std::stringstream ss;
        ss << std::put_time(std::localtime(&time), "%I:%M:%S");
        ss << '.' << std::setfill('0') << std::setw(3) << ms.count();
        ss << std::put_time(std::localtime(&time), " %p");
        return ss.str();
    }

}