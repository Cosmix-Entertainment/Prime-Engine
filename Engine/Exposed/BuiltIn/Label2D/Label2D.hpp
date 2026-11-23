
#pragma once

#include "../../../Core/Runtime/runtime.hpp"

#include "../CanvasItem/CanvasItem.hpp"
#include <string>

PrimeExposed(Label2D, CanvasItem) {

    public:
        Label2D();
        ~Label2D();
        std::string text;
        
};