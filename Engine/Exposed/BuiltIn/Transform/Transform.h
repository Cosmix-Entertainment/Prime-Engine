
#pragma once

#include "../../Proto/Proto.h"

class Transform : public Exposed {
    
    const char* name;

    public:
        long double x, y, z = 0;
        Transform();
        virtual ~Transform();
        virtual void update();

};
