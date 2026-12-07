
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
        bool FullScreen = false;
        Prime::Panes::NWindow *newWin;
        // Whether the Vulkan swapchain has been attached yet. Attach is deferred
        // to the first Process() - see the comment there.
        bool attached = false;
    public:
        std::string Title;
        // BOTH need the = 500. In C++ `int width, height = 500;` initialises
        // ONLY height; width stays garbage. That garbage reached CreateWindow
        // and produced a 2560x1440 swapchain instead of 500x500.
        int width = 500, height = 500;
        Window();
        ~Window();
        Prime::Panes::NWindow RetrieveNative();


        void SetFullScreen(bool val);
        bool GetFullSceen();
        void SetSize(int width, int height);

        // ---- WHERE THIS WINDOW RENDERS -------------------------------------
        // 0 (the default) is the window's OWN target. Any other id is a
        // RenderTexture: the frame renders into that texture instead and the
        // composite still puts it on screen, so a RenderTexture is a drop-in
        // replacement for "render to the window" without touching a shader.
        //
        // Kept as a field and a setter rather than a pointer to the node: an id
        // survives the node being destroyed (PresentWindow falls back to the
        // window's own target on an unknown id), where a pointer would dangle.
        uint64_t targetId = 0;
        void SetTarget(uint64_t id);

        // Process(), not update(): Exposed declares virtual Process() and
        // Update() calls it. A subclass defining update() is a DIFFERENT
        // function and simply never gets called - which is why the window
        // never rendered.
        virtual void Process();
};


