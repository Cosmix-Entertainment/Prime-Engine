
#include "Transform.hpp"

Transform3D::Transform3D() {
    // Start from a valid matrix rather than all-zeroes: an all-zero matrix
    // collapses everything to the origin, so a transform that was never touched
    // would hide its owner instead of leaving it alone.
    Rebuild();
}

Transform3D::~Transform3D() {

}

void Transform3D::Process() {
    // Rebuild EVERY FRAME from the fields, not only from the setters.
    //
    // Why: a script sets a property BY NAME through reflection, which writes the
    // field directly and never calls SetRotation - so a matrix built only in the
    // setters goes stale the moment a script touches it. Proven: a script set
    // "rotation" to 45 and GetRotation read it back correctly while the matrix
    // stayed identity. Rebuilding here makes every write path correct, whether
    // it is a setter, a script, or a scene load.
    //
    // Cheap: 16 floats. The alternative - a dirty flag on every field - cannot
    // work for reflection, which writes fields behind the class's back.
    Rebuild();
}

// ---------------------------------------------------------------------------
// Rebuild - the ONLY place WorldMatrix is written.
// ---------------------------------------------------------------------------
// Read this as building the matrix column by column. Column 3 is translation,
// columns 0-2 are the rotation's three axes each stretched by its scale.
//
// Compose() in math.hpp does exactly this arithmetic, so there is one
// implementation of the layout rather than two that can drift.
void Transform3D::Rebuild() {
    // The fields are degrees (what a person writes); Compose wants radians.
    Prime::Math::Vec3 radians{
        Prime::Math::Radians(rotation.x),
        Prime::Math::Radians(rotation.y),
        Prime::Math::Radians(rotation.z)
    };
    WorldMatrix = Prime::Math::Compose(position, radians, scaleFactor);
}

// ---------------------------------------------------------------------------
// The setters: write a field, then rebuild.
// ---------------------------------------------------------------------------
// Every setter ends with Rebuild() so the matrix is never stale. That is the
// whole reason these exist instead of writing fields directly - a field change
// on its own would leave WorldMatrix describing the OLD position.
void Transform3D::SetPosition(double x, double y, double z) {
    // double in, float stored: a script sends 64-bit numbers, the matrix is
    // GPU-facing and float.
    position = Prime::Math::Vec3{ (float)x, (float)y, (float)z };
    Rebuild();
}

void Transform3D::SetRotation(double x, double y, double z) {
    // DEGREES. Rotating by 90 here turns +X into +Y, not +X into -Y.
    rotation = Prime::Math::Vec3{ (float)x, (float)y, (float)z };
    Rebuild();
}

void Transform3D::SetScale(double x, double y, double z) {
    scaleFactor = Prime::Math::Vec3{ (float)x, (float)y, (float)z };
    Rebuild();
}

// ---------------------------------------------------------------------------
// The getters: the stored fields, NOT the matrix.
// ---------------------------------------------------------------------------
// Reading back out of the matrix is possible for position (it is just column 3)
// but not reliably for rotation - at gimbal lock two axes collapse into one, and
// a negative scale flips handedness so the angles come out mirrored. Returning
// what was set avoids all of that.
Prime::Math::Vec3 Transform3D::GetPosition() {
    return position;
}

Prime::Math::Vec3 Transform3D::GetRotation() {
    return rotation;
}

Prime::Math::Vec3 Transform3D::GetScale() {
    return scaleFactor;
}
