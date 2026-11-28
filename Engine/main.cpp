
#include "Core/Monorail/Monorail.hpp"

int main() {
    bool monorail = Prime::Monorail::C::gI().Initialize();
    if (!monorail) {return 1;}

    RequestCreate("Window", "Main (DEBUG)");
    RequestCreate("Transform", "Main (DEBUG)");

    int result = Prime::Monorail::C::gI().Run();
    
    Prime::Monorail::C::gI().Deinitialize();

    return result;
}