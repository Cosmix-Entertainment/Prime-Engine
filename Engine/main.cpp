#include <SDL3/SDL.h>

#include "Exposed/BuiltIn/Window/Window_Exposed.hpp"

#include "Exposed/BuiltIn/Transform/Transform.hpp"

#include <chrono>
#include <thread>

// SDL now owns the window, the GL context and the event loop, so there is no
// poll.h / wayland-client / libdecor here any more. The probe stays as a live
// proof the archive resolved: if this line is missing or wrong, the link broke.
//
// SDL3 packs the version into ONE int (SDL_VERSIONNUM: major*1000000 +
// minor*1000 + patch) - unlike SDL2, which filled a struct. So the extractor
// macros are how you read it.
static void primeSDLProbe() {
    int v = SDL_GetVersion();
    std::cout << "[SDL] linked, version "
              << SDL_VERSIONNUM_MAJOR(v) << "."
              << SDL_VERSIONNUM_MINOR(v) << "."
              << SDL_VERSIONNUM_MICRO(v) << std::endl;
}

int main() {
    primeSDLProbe();
    if (!init_platform()) return 1;

    // "Window", not "TLWindow": PRM_RegisterClass registers under the class
    // name, so this string must match Window_Exposed.cpp exactly.
    RequestCreate("Window", "Main (DEBUG)");
    RequestCreate("Transform", "Main (DEBUG)");

    while (ProtoInfo::ProtoDoingCycle) {

        // Events first: this is what marks a window should_close, and it is
        // also what keeps the compositor responsive. Without it a Wayland
        // window never repaints and the loop looks hung.
        //
        // A quit request (SIGTERM/SIGINT, or the WM's quit) stops the loop
        // directly. Without this the signal was swallowed: SDL turned it into
        // SDL_EVENT_QUIT and nothing read it, so a `timeout 6` run survived
        // 4 hours and had to be SIGKILLed.
        if (poll_events()) {
            RequestShutdown();
            break;
        }

        Update();

        std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }

    RegistryShutdown();

    cleanup_platform();
    return 0;
}