
#include "Window_Exposed.h"


TLWindow::TLWindow() {
    Exposed::SetName("Window");
    newWin = create_window("sup brotha", 500, 500, 0.0f, 0.3f, 0.4f);
};

TLWindow::~TLWindow() {
    destroy_window(newWin);
};

void TLWindow::update() {
    if (newWin->should_close) {
        queue_deletion = true;
    }
    render_window(newWin);
}

PRM_RegisterClass(TLWindow)