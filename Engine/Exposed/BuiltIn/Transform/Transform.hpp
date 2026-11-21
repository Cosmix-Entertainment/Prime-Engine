
#pragma once

#include "../../Proto/Proto.hpp"

PrimeExposed(Transform, Exposed) {
    
    const char* name;

    public:
        long double x, y, z = 0;
        Transform();
        virtual ~Transform();
        virtual void update();

};
