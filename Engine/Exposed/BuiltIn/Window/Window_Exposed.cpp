
#include "Window_Exposed.hpp"


Window::Window() {
    Exposed::SetName("Window");
    newWin = Prime::Panes::C::gI().CreateWindow(500, 500, 0.0f, 0.3f, 0.4f, "HEY BRODDA");
};

Window::~Window() {
    Prime::Panes::C::gI().DestroyWindow(newWin);
};

void Window::Process() {
    if (newWin->should_close) {
        // POLICY: the window knows the reason to stop, so it asks. The engine
        // loop only reads the flag, so adding another reason later (a quit
        // menu item, a scene finish) means calling this too - not editing
        // Update() again.
        queue_deletion = true;
        RequestShutdown();
        return;                     // nothing to draw into a closing window
    }
    Prime::Panes::C::gI().RenderWindow(newWin);
}

// The macro registers under the STRING "Window", so RequestCreate("Window")
// is what finds it now - the name in main.cpp must match this exactly.
PRM_RegisterClass(Window)