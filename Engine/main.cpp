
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

        // PROBE: a RenderTexture at its OWN size and a colour nothing else uses.
        // If the window shows magenta with the triangle scaled from 512x384,
        // the target is what the frame rendered into and the composite sampled.
        auto rt = Prime::Kinetic::C::gI().Create("RenderTexture");
        if (Prime::Kinetic::Exposed* node = Prime::Kinetic::C::gI().GetHandles().resolve(rt)) {
            node->SetProperty("width", 512);
            node->SetProperty("height", 384);
            node->SetProperty("r", 0.5f);
            node->SetProperty("g", 0.0f);
            node->SetProperty("b", 0.5f);
            // OnReady already ran at Create, so the target exists now.
            win->Call("SetTarget", std::any_cast<uint64_t>(node->Call("GetTarget")));
        }
    }


    int result = Prime::Monorail::C::gI().Run();


    Prime::Monorail::C::gI().Deinitialize();

    return result;
}