
#pragma once

#include "../../../third_party/NRI/Include/NRI.h"
#include "../../../third_party/NRI/Include/Extensions/NRIDeviceCreation.h"
#include "../../../third_party/NRI/Include/Extensions/NRISwapChain.h"
#include "../../../third_party/NRI/Include/Extensions/NRIHelper.h"
#include <cstdint>
#include "../OS/IO/O/log/log.hpp"

namespace Prime::Atmosphere {

    struct C {

        static C& gI() {
            static C instance;
            return instance;
    }


    C(const C&) = delete;
    C& operator=(const C&) = delete;
    C(C&&) = delete;
    C& operator=(const C&&) = delete;


    

    bool Initialize();
    void Deinitialize();

    private:
        static const uint32_t aDescriptionCount = 8;
        nri::AdapterDesc aDesc[aDescriptionCount] = {};
        C() = default;
        ~C() = default;

        uint32_t chosenAdapter = UINT32_MAX;

        bool Enumerate();

    };

}