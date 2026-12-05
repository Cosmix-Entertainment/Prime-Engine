
#include "Core/Exposed/Exposed.hpp"
#include "Core/Kinetic/Kinetic.hpp"
#include "Core/Monorail/Monorail.hpp"



int main() {
    bool monorail = Prime::Monorail::C::gI().Initialize();
    if (!monorail) {return 1;}

    auto window = Prime::Kinetic::C::gI().Create("Window");
    auto window2 = Prime::Kinetic::C::gI().Create("Window");
    Prime::Kinetic::C::gI().Create("Transform3D");
    
    if (Prime::Kinetic::Exposed* win = Prime::Kinetic::C::gI().GetHandles().resolve(window)) {
        win->SetProperty("Title", std::string("Engine"));
    }

    if (Prime::Kinetic::Exposed* win = Prime::Kinetic::C::gI().GetHandles().resolve(window2)) {
        win->SetProperty("Title", std::string("Settings"));
    }


    int result = Prime::Monorail::C::gI().Run();


    Prime::Monorail::C::gI().Deinitialize();

    return result;
}