
#pragma once

#include "../../../Core/Registry/Registry.hpp"

#include "../../../Core/Exposed/Exposed.hpp"

PrimeExposed(Viewport, Prime::Kinetic::Exposed) {
    // NO 'const char* name' here - see Transform.hpp for why. Exposed owns a
    // std::string name; redeclaring HIDES it, and both members reflect as
    // "name". This one is never initialised either, so it is a dead pointer.
    public:
        Viewport();
        virtual ~Viewport();
        // Process(), not update() - see Transform.h for why.
        virtual void Process();
};