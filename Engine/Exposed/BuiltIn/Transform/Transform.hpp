
#pragma once

#include "../../../Core/Registry/Registry.hpp"

#include "../../../Core/Exposed/Exposed.hpp"


PrimeExposed(Transform, Prime::Kinetic::Exposed) {
    
    // NO 'const char* name' here. Exposed owns a std::string name; redeclaring
    // it does not override, it HIDES - and the compiler says nothing. Worse now
    // that fields are reflected: both members are named "name", so the map entry
    // would hold whichever the reflection walked, and TriggerCall reads
    // Exposed::name while GetProperty("name") hands back the other one.
    public:
        long double x, y, z = 0;
        Transform();
        virtual ~Transform();
        // Process(), not update(): Exposed declares virtual Process() and
        // Update() calls it. A subclass defining update() is a DIFFERENT
        // function and simply never gets called.
        virtual void Process();

};
