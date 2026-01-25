
#include "Exposed/BuiltIn/Window_Exposed.h"

int main() {
    init_wayland_egl();
    CreateExposed();
    app.running = true;
    while (app.running) {
        // Dispatch Wayland events (handles window events, resizes, close, etc.)
        wl_display_dispatch_pending(app.display);
        
        // Render your window(s)
        Update();
        
        // Your engine's frame logic here
    }
    
    cleanup_wayland();
    
    return 0;
}