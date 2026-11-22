
#pragma once

#include "../../../Core/Runtime/runtime.hpp"
#include <string>

PrimeExposed(Script, Exposed) {
    public:
        std::string ScriptPath;
        // you very rarely want a script to be disabled, which is why I find calling it disabled better
        bool disabled = false;
        virtual void OnReady();
        virtual void update();

        Script();
        ~Script();

};