
#pragma once

#include "../../../Core/Panes/Panes.hpp"

#include "../../../Core/Registry/Registry.hpp"

#include "../../../Core/Exposed/Exposed.hpp"


// Was TLWindow. The platform struct that used to own the name 'Window' is now
// NativeWindow, so this node can finally be called what it is.
// 'newWin' is typed NWindow* - a plain 'Window*' here would now mean this
// class, not the window handle.
PrimeExposed(Window, Prime::Kinetic::Exposed) {
    
    private:
        Prime::Panes::NWindow *newWin;
        // Whether the Vulkan swapchain has been attached yet. Attach is deferred
        // to the first Process() - see the comment there.
        bool attached = false;
    public:
        std::string Title;
        Window();
        ~Window();
        Prime::Panes::NWindow RetrieveNative();
        // Process(), not update(): Exposed declares virtual Process() and
        // Update() calls it. A subclass defining update() is a DIFFERENT
        // function and simply never gets called - which is why the window
        // never rendered.
        virtual void Process();
};


