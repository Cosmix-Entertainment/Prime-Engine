
#include "Core/Exposed/Exposed.hpp"
#include "Core/Kinetic/Kinetic.hpp"
#include "Core/Monorail/Monorail.hpp"



int main() {
    bool monorail = Prime::Monorail::C::gI().Initialize();
    if (!monorail) {return 1;}

    auto window = Prime::Kinetic::C::gI().Create("Window");

    Prime::Kinetic::C::gI().Create("Transform3D");
    
    if (Prime::Kinetic::Exposed* win = Prime::Kinetic::C::gI().GetHandles().resolve(window)) {
        win->SetProperty("Title", std::string("Viewport"));
        win->Call("SetSize", 2560, 1440);
        win->Call("SetFullScreen", false);
        
    }


    int result = Prime::Monorail::C::gI().Run();


    Prime::Monorail::C::gI().Deinitialize();

    return result;
}