
#pragma once

#include <iostream>


class Exposed {

    char* name;

    const char* UUID;
    Exposed();
    virtual void Setup();
    
    public:
    void TriggerCall(const char* msg);



};