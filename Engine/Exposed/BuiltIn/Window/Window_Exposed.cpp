
#include "Window_Exposed.hpp"


Window::Window() {
    name = "Window";
    newWin = Prime::Panes::C::gI().CreateWindow(500, 500, 0.0f, 0.3f, 0.4f, "HEY BRODDA");
};

Window::~Window() {
    Prime::Panes::C::gI().DestroyWindow(newWin);
};

void Window::Process() {
    newWin->name = Title;
    if (newWin->should_close) {
        // POLICY: the window knows the reason to stop, so it asks. The engine
        // loop only reads the flag, so adding another reason later (a quit
        // menu item, a scene finish) means calling this too - not editing
        // Update() again.
        queue_deletion = true;
        // NOT Registry::Shutdown(). Shutdown erases every DataClass, which
        // erases every `fields` vector - so after the first window closes,
        // anything still live throws "Reflected member not found" out of
        // FindFieldOrThrow's .at(ClassName). Deinitialize() already calls it,
        // once, after the tree is gone. The class NAMES survive either way:
        // they are define_static_string, so the map keys outlive the map.
        return;                     // nothing to draw into a closing window
    }
    Prime::Panes::C::gI().RenderWindow(newWin);
}