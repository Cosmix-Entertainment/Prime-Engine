
#include "Transform3D.hpp"

Transform3D::Transform3D() {
    SetName("Transform3D");
}

Transform3D::~Transform3D() {
    TriggerCall("deleted");
}

void Transform3D::update() {
}

