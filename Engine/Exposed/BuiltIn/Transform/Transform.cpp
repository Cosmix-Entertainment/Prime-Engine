
#include "Transform.h"

Transform::Transform() {

}

Transform::~Transform() {

}

void Transform::Process() {
    TriggerCall("Process");
}

PRM_RegisterClass(Transform)