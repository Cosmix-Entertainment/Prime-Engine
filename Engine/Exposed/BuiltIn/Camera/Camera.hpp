#pragma once

#include "../../../Core/Runtime/runtime.hpp"

#include "../../../Core/Math/math.h"

// A perspective camera, as an Exposed node.
//
// It is a node rather than a global because a camera is a thing in the world
// that can be moved, animated, parented, and deleted like anything else. That
// is the Prime way: no special-case global state.
//
// The camera does not draw. It exists to hand a view-projection matrix to
// whatever draws. A window that owns a camera queries it each frame.
PrimeExposed(Camera, Exposed) {
    private:
        Vec3 eye    = Vec3(0.0f, 0.0f, 3.0f);
        Vec3 target = Vec3(0.0f, 0.0f, 0.0f);
        Vec3 up     = Vec3(0.0f, 1.0f, 0.0f);

        float fovYDegrees = 60.0f;
        float zNear       = 0.1f;
        float aspectRatio = 1.0f;
        float zFar        = 100.0f;

        // Cached matrices, rebuilt when something changes.
        Mat4 view;
        Mat4 projection;
        Mat4 viewProjection;
        bool dirty = true;

        void rebuild();

    public:
        Camera();
        virtual ~Camera();

        virtual void update();

        // Handles WindowResized: recomputes the projection from the new
        // aspect ratio. This replaces the old arrangement where TLWindow
        // reached into the camera every frame - the camera now reacts to a
        // notification instead of being poked by something that owns it.
        virtual void onEvent(const Event& event);

        // Move the camera. Marks the matrices dirty.
        void setPosition(const Vec3& position);
        void setTarget(const Vec3& lookAt);
        void setUp(const Vec3& upVector);

        // Projection settings. aspect is width/height, which changes on resize.
        void setPerspective(float fovYDegrees, float aspect, float zNear, float zFar);

        Vec3 position() const;
        Vec3 lookTarget() const;

        // The combined projection * view matrix, ready to upload. Rebuilds
        // lazily if anything changed.
        const Mat4& matrix();

        // For callers that want the pieces separately.
        const Mat4& viewMatrix();
        const Mat4& projectionMatrix();
};
