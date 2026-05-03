
#include "Transform.h"

Transform::Transform() {

}

Transform::~Transform() {

}

void Transform::update() {
    TriggerCall("Update");
}

PRM_RegisterClass(Transform)