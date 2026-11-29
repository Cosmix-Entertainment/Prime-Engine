
#pragma once

#include "../Atmosphere/Atmosphere.hpp"
#include "../OS/IO/O/log/log.hpp"
#include "../Panes/Panes.hpp"
#include "../Registry/Registry.hpp"
#include "../Kinetic/Kinetic.hpp"

#include <chrono>
#include <thread>


namespace Prime::Monorail {
    
    struct C {

        static C& gI() {
            static C instance;
            return instance;
    }


    C(const C&) = delete;
    C& operator=(const C&) = delete;
    C(C&&) = delete;
    C& operator=(C&&) = delete;


    bool Initialize();
    void Deinitialize();
    int Run();

    private:
        C() = default;
        ~C() = default;

    };

}