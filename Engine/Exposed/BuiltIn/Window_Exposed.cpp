
#include "Window_Exposed.h"


TLWindow::TLWindow() {
    Exposed::SetName("Window");
    newWin = create_window("sup brotha", 500, 500, 250, 250, 250);
};

TLWindow::~TLWindow() {
    destroy_window(newWin);
};

PRM_RegisterClass(TLWindow)