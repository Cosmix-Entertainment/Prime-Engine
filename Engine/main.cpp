
#include "Exposed/BuiltIn/Window_Exposed.h"

#include "Exposed/BuiltIn/Transform/Transform.h"

#include <chrono>
#include <thread>

#include <poll.h>

int main() {
    init_wayland_egl();
    
    RequestCreate("TLWindow", "Main (DEBUG)");
    RequestCreate("Transform", "Main (DEBUG)");
    app.running = true;
    
    while (ProtoInfo::ProtoDoingCycle) {

        libdecor_dispatch(app.decor_context, 0);

        struct pollfd fds = {
            .fd = wl_display_get_fd(app.display),
            .events = POLLIN,
        };
        
        wl_display_flush(app.display);
        
        if (poll(&fds, 1, 1) > 0) {
            wl_display_dispatch(app.display);
            libdecor_dispatch(app.decor_context, 0);
        }
        
        Update();
        
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }

    RegistryShutdown();
    
    cleanup_wayland();
    return 0;
}