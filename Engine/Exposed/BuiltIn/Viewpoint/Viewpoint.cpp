
#include "Viewpoint.hpp"

Viewpoint::Viewpoint() {
    // The matrix starts as identity, so a viewpoint created and never configured
    // still has a usable value rather than uninitialised floats.
    ViewProjection = Prime::Math::Mat4::Identity();
    Rebuild();
}

Viewpoint::~Viewpoint() {

}

// The rotation field as a matrix, in radians. One helper because Rebuild and
// Forward both need it - two copies of this six-line build is exactly what
// drifts apart.
Prime::Math::Mat4 Viewpoint::RotationMatrix() {
    return Prime::Math::Compose(
        Prime::Math::Vec3{},
        Prime::Math::Vec3{
            Prime::Math::Radians((float)rotation.x),
            Prime::Math::Radians((float)rotation.y),
            Prime::Math::Radians((float)rotation.z) },
        Prime::Math::Vec3{ 1.0f, 1.0f, 1.0f });
}

// ---------------------------------------------------------------------------
// Rebuild - compose ViewProjection from the current fields.
// ---------------------------------------------------------------------------
// WHY EVERY FRAME, not only in the setters: a script sets a property BY NAME
// through Reflection, which writes the FIELD directly and never calls
// SetPosition. A matrix built only in the setters would then stay stale while
// GetPosition read the new value back - the exact bug Transform3D hit. Rebuilding
// here makes every write path correct: a setter, a script, or a scene load.
//
// The cost is 16 floats a frame; a dirty flag cannot work because Reflection
// bypasses it.
void Viewpoint::Rebuild() {
    // Forward and up both come out of the rotation, so roll is honoured and the
    // two can never become parallel - LookAt's Cross(f, up) would degenerate if
    // up were a fixed world vector and the eye looked straight up or down.
    // The base pose looks down -Z (math.hpp:162), which is the engine's
    // right-handed convention; +Y is up.
    Prime::Math::Mat4 rotationMatrix = RotationMatrix();

    Prime::Math::Vec3 forward = Prime::Math::TransformDirection(
        rotationMatrix, Prime::Math::Vec3{ 0.0f, 0.0f, -1.0f });
    Prime::Math::Vec3 up = Prime::Math::TransformDirection(
        rotationMatrix, Prime::Math::Vec3{ 0.0f, 1.0f, 0.0f });

    // Guard the degenerate case: a zero forward (rotation producing nothing) has
    // no direction to look along, so fall back to the base pose rather than
    // normalising a zero vector into a matrix of NaN.
    if (Prime::Math::Length(forward) <= 0.0f) forward = Prime::Math::Vec3{ 0.0f, 0.0f, -1.0f };
    if (Prime::Math::Length(up) <= 0.0f) up = Prime::Math::Vec3{ 0.0f, 1.0f, 0.0f };

    Prime::Math::Vec3 eye = position;
    Prime::Math::Mat4 view = Prime::Math::LookAt(eye, eye + forward, up);
    Prime::Math::Mat4 projection = Prime::Math::Perspective(
        (float)fovY, (float)aspect, (float)nearZ, (float)farZ);

    // operator* is "a then b" for `b * a` (math.hpp:93), so projection * view
    // applies the view first and the projection second - which is what a
    // view-projection matrix means.
    ViewProjection = projection * view;
}

void Viewpoint::Process() {
    Rebuild();
}

void Viewpoint::SetPosition(double x, double y, double z) {
    // double in, float stored: a script sends 64-bit numbers, the matrix is
    // GPU-facing and float.
    position = Prime::Math::Vec3{ (float)x, (float)y, (float)z };
    Rebuild();
}

void Viewpoint::SetRotation(double x, double y, double z) {
    // DEGREES, matching Transform3D.
    rotation = Prime::Math::Vec3{ (float)x, (float)y, (float)z };
    Rebuild();
}

void Viewpoint::SetFovY(double degrees) {
    fovY = degrees;
    Rebuild();
}

void Viewpoint::SetAspect(double ratio) {
    // A zero or negative aspect collapses the matrix, so keep the old one.
    if (ratio > 0.0) aspect = ratio;
    Rebuild();
}

void Viewpoint::SetNearFar(double nearPlane, double farPlane) {
    // near must be > 0 (a divide by zero is infinite) and far > near.
    if (nearPlane > 0.0) nearZ = nearPlane;
    if (farPlane > nearZ) farZ = farPlane;
    Rebuild();
}

Prime::Math::Vec3 Viewpoint::GetPosition() {
    return position;
}

Prime::Math::Vec3 Viewpoint::GetRotation() {
    return rotation;
}

Prime::Math::Vec3 Viewpoint::Forward() {
    return Prime::Math::Normalise(Prime::Math::TransformDirection(
        RotationMatrix(), Prime::Math::Vec3{ 0.0f, 0.0f, -1.0f }));
}
