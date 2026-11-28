
#include "Monorail.hpp"

namespace Prime::Monorail {

    bool C::Initialize() {
        OS::IO::O::log("Monorail", "Initialize", "Monorail Initialize Running");
        bool atmosphere = Atmosphere::C::gI().Initialize();
        bool panes = Panes::C::gI().Initialize();
        
        if (atmosphere == false || panes == false) {
            Panes::C::gI().Deinitialize();
            OS::IO::O::log("Monorail", "Initialize", "There was a problem Initializing");
            return false;
        }
        
        return true;
    }


    // eventually the engine Runtime will be moved in here
    int C::Run() {
        
        while (ProtoInfo::ProtoDoingCycle) {

            // Events first: this is what marks a window should_close, and it is
            // also what keeps the compositor responsive. Without it a Wayland
            // window never repaints and the loop looks hung.
            //
            // A quit request (SIGTERM/SIGINT, or the WM's quit) stops the loop
            // directly. Without this the signal was swallowed: SDL turned it into
            // SDL_EVENT_QUIT and nothing read it, so a `timeout 6` run survived
            // 4 hours and had to be SIGKILLed.
            if (Prime::Panes::C::gI().Poll()) {
                RequestShutdown();
                break;
            }

            Update();

            std::this_thread::sleep_for(std::chrono::milliseconds(16));
        }
        
        return 0;
    }

    void C::Deinitialize() {
        OS::IO::O::log("Monorail", "Deinitialize", "Monorail Deinitialize Running");
        RegistryShutdown();
        Prime::Panes::C::gI().Deinitialize();
    }
}