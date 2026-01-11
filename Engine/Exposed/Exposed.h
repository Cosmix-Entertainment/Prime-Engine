
#pragma once

#include <iostream>

#include <string>

#include "../Proto/Proto.h"

class Exposed {

    std::string name = "DEFAULT";

    std::string UUID = "76f02358-482f-4d3a-a386-aff570f3d2c7";
    
    protected:
        void SetName(std::string name);
    
    public:
        Exposed();
        ~Exposed();
        void TriggerCall(std::string msg);



};