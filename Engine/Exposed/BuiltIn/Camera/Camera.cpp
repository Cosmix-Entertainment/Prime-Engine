#include "Camera.hpp"

#include "../Window_Exposed.hpp"   // for kWindowResized and WindowResizedPayload

#include <cmath>

// 60 degrees in radians. Kept as a constant so the conversion is written once.
static constexpr float DEG_TO_RAD = 3.14159265358979323846f / 180.0f;

Camera::Camera() {
    SetName("Camera");

    // Subscribe here, in the constructor, so the subscription exists for the
    // whole life of the object. Because the bit lives on the node itself,
    // there is nothing to unregister in the destructor.
    listenFor(kWindowResized);

    rebuild();
}

Camera::~Camera() {
    TriggerCall("Camera Deleted");
}

void Camera::onEvent(const Event& event) {
    if (event.type != &kWindowResized) return;

    // The payload is typed now. It is only valid for this call, so we copy the
    // values out immediately rather than holding the pointer.
    if (event.payload == nullptr) return;
    const WindowResizedPayload* resized =
        static_cast<const WindowResizedPayload*>(event.payload);

    // Guard against a zero height so a minimised window cannot produce a
    // division by zero (and an infinite aspect ratio, which would make the
    // projection matrix all NaNs).
    float width  = static_cast<float>(resized->width);
    float height = (resized->height > 0) ? static_cast<float>(resized->height) : 1.0f;
    float aspect = width / height;

    TriggerCall("WindowResized -> Recomputing Projection");

    setPerspective(fovYDegrees, aspect, zNear, zFar);
}

void Camera::rebuild() {
    view = Mat4::lookAt(eye, target, up);
    projection = Mat4::perspective(fovYDegrees * DEG_TO_RAD, aspectRatio, zNear, zFar);
    // Order matters: vertices are transformed by view first (world -> camera),
    // then by projection (camera -> clip). In column-major maths that is
    // projection * view, applied right-to-left to a column vector.
    viewProjection = projection * view;
    dirty = false;
}

void Camera::update() {
    // No per-frame animation yet. A camera that moves would set dirty here.
}

void Camera::setPosition(const Vec3& position) {
    eye = position;
    dirty = true;
}

void Camera::setTarget(const Vec3& lookAt) {
    target = lookAt;
    dirty = true;
}

void Camera::setUp(const Vec3& upVector) {
    up = upVector;
    dirty = true;
}

void Camera::setPerspective(float fovYDegreesIn, float aspect, float nearPlane, float farPlane) {
    fovYDegrees = fovYDegreesIn;
    zNear = nearPlane;
    zFar = farPlane;
    aspectRatio = aspect;

    // Mark dirty rather than rebuilding here. Rebuilding with the cached
    // `view` was a real bug: if setPosition() ran first, `view` was stale, and
    // this function then set dirty = false, freezing that stale result forever.
    // Setting dirty lets matrix() rebuild everything from current state.
    dirty = true;
}

Vec3 Camera::position() const {
    return eye;
}

Vec3 Camera::lookTarget() const {
    return target;
}

const Mat4& Camera::matrix() {
    if (dirty) rebuild();
    return viewProjection;
}

const Mat4& Camera::viewMatrix() {
    if (dirty) rebuild();
    return view;
}

const Mat4& Camera::projectionMatrix() {
    if (dirty) rebuild();
    return projection;
}

