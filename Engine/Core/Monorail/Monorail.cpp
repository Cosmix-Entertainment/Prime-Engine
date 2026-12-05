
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
        auto& kinetic = Prime::Kinetic::C::gI();

        while (kinetic.Running) {
            // Events first: marks a window should_close and keeps the compositor responsive.
            if (Prime::Panes::C::gI().Poll()) {
                kinetic.Running = false;
                break;
            }

            // Tick all live objects in Kinetic's tree and process queue_deletion
            kinetic.Run();

            std::this_thread::sleep_for(std::chrono::milliseconds(16));
        }

        return 0;
    }


    void C::Deinitialize() {
        OS::IO::O::log("Monorail", "Deinitialize", "Monorail Deinitialize Running");
        Prime::Kinetic::C::gI().Deinitialize();
        Prime::Registry::Shutdown();
        // Atmosphere BEFORE Panes: the device outlives the windows it will
        // present into, so it must die first. Reverse of Initialize's order.
        Prime::Atmosphere::C::gI().Deinitialize();
        Prime::Panes::C::gI().Deinitialize();
    }
}