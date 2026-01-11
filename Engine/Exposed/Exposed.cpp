
#include "Exposed.h"

void Exposed::TriggerCall(std::string msg) {
    std::cout << "<Exposed>(" << name << ":" << UUID << ")[" << msg << "]" << std::endl;
}


Exposed::Exposed() {
    UUID = generateUUIDv4();
    TriggerCall("Generated UUIDv4");
    TriggerCall("Created");
    
}

Exposed::~Exposed() {
    TriggerCall("Deleted");
}

void Exposed::SetName(std::string SetName) {
    name = SetName;

    std::string msg = "Set Name to '" + SetName + "'";
    TriggerCall(msg);
}