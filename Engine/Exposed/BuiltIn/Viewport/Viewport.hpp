
#pragma once

#include "../../Proto/Proto.hpp"

class Viewport : public Exposed {
    const char* name;
    public:
        Viewport();
        virtual ~Viewport();
        // Process(), not update() - see Transform.h for why.
        virtual void Process();
};