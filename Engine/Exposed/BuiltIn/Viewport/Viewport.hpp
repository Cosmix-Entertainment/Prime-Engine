
#pragma once

#include "../../../Core/Runtime/runtime.hpp"

PrimeExposed(Viewport, Exposed) {
    public:
        Viewport();
        virtual ~Viewport();
        virtual void update();
};