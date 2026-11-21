
#pragma once

#include "../../Proto/Proto.hpp"

PrimeExposed(Viewport, Exposed) {
    const char* name;
    public:
        Viewport();
        virtual ~Viewport();
        virtual void update();
};