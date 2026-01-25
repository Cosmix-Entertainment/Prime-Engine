
#pragma once


#include "../Proto/Proto.h"

#include "../../Platform/Linux/platform.h"


class TLWindow : public Exposed {
    
    const char* name;
    private:
        Window *newWin;
    public:
        TLWindow();
        ~TLWindow();
        void update();
};


