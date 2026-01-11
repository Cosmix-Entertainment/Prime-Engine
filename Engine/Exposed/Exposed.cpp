
#include "Exposed.h"

void Exposed::TriggerCall(const char* msg) {
    std::cout << "<Exposed>(" << name << ")[" << msg << "]" << std::endl;
}


Exposed::Exposed() {
    TriggerCall("Created");
}