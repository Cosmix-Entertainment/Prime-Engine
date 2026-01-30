
#pragma once

#include "../../Proto/Proto.h"

class Viewport : public Exposed {
    const char* name;
    public:
        Viewport();
        virtual ~Viewport();
        virtual void update();
};