
#include "script.hpp"

void Script::OnReady() {

}

void Script::update() {

}

Script::Script() {

}

Script::~Script() {
    TriggerCall("Deleted");
}