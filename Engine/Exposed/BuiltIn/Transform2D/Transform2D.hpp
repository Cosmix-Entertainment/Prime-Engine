
#pragma once

#include "../../../Core/Runtime/runtime.hpp"

#include "../../../Core/Math/math.h"


PrimeExposed(Transform2D, Exposed) {
    public:
        Transform2D();
        ~Transform2D();

        Vec2 position = Vec2(0.0, 0.0);
        float rotation = 0.0;
        Vec2 scale = Vec2(1.0, 1.0);

};