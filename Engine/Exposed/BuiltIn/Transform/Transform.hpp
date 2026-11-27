
#pragma once

#include "../../Proto/Proto.hpp"

class Transform : public Exposed {
    
    const char* name;

    public:
        long double x, y, z = 0;
        Transform();
        virtual ~Transform();
        // Process(), not update(): Exposed declares virtual Process() and
        // Update() calls it. A subclass defining update() is a DIFFERENT
        // function and simply never gets called.
        virtual void Process();

};
