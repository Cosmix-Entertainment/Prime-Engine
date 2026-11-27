
#pragma once


#include "../../Proto/Proto.hpp"

#include "../../../Platform/Linux/platform.h"


// Was TLWindow. The platform struct that used to own the name 'Window' is now
// NativeWindow (see platform.h), so this node can finally be called what it is.
// 'newWin' is typed NativeWindow* - a plain 'Window*' here would now mean this
// class, not the platform struct.
class Window : public Exposed {
    
    const char* name;
    private:
        NativeWindow *newWin;
    public:
        Window();
        ~Window();
        // Process(), not update(): Exposed declares virtual Process() and
        // Update() calls it. A subclass defining update() is a DIFFERENT
        // function and simply never gets called - which is why the window
        // never rendered.
        virtual void Process();
};


