
#pragma once


#include "../Exposed.h"




class Window : public Exposed {
    
    const char* name;
    public:
        Window();
        ~Window();
};

PRM_RegisterClass(Window)
