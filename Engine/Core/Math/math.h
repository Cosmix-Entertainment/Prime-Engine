#pragma once

// Minimal 4x4 matrix math.
//
// Deliberately small: this is a column-major float[16], matching what GL wants
// in glUniformMatrix4fv(..., GL_FALSE, ...) and what Slang's uniform block
// layout(row_major) expects (verified empirically - see the comment in
// camera.cpp for how that was tested).
//
// Indexing: m[col * 4 + row]. So the translation lives in m[12], m[13], m[14].
// That is the layout OpenGL calls "column-major".
//
// This is not a general-purpose math library. It has exactly what the camera
// needs, so there is nothing here you have to take on faith.

#include <cmath>

// A 2D vector: two floats.
//
// WHY THIS EXISTS: a UV coordinate is a 2D pair, and a 2D game's position is
// too. Without Vec2, both would have to be squeezed into a Vec3 with a wasted
// z, or stored as two loose floats - and loose floats cannot be bound, because
// FieldType only knows whole types.
//
// Deliberately minimal: it has what a UV needs (a pair of numbers, equality for
// binding's Sync mode) and what 2D maths will need later. No cross product -
// that is a 3D idea.
struct Vec2 {
    float x = 0.0f;
    float y = 0.0f;

    Vec2() {}
    Vec2(float x, float y) : x(x), y(y) {}

    Vec2 operator+(const Vec2& o) const { return Vec2(x + o.x, y + o.y); }
    Vec2 operator-(const Vec2& o) const { return Vec2(x - o.x, y - o.y); }
    Vec2 operator*(float s) const { return Vec2(x * s, y * s); }

    float dot(const Vec2& o) const { return x * o.x + y * o.y; }
    float length() const { return std::sqrt(dot(*this)); }

    // Unit-length copy, guarded against zero length so a degenerate UV or
    // direction does not produce NaNs silently. Same reasoning as Vec3.
    Vec2 normalised() const {
        float len = length();
        if (len < 1e-6f) return Vec2(0.0f, 0.0f);
        return Vec2(x / len, y / len);
    }

    // Exact equality, for binding's Sync mode - same reasoning as Vec3: a
    // value that changed has changed.
    bool operator==(const Vec2& o) const { return x == o.x && y == o.y; }
    bool operator!=(const Vec2& o) const { return !(*this == o); }
};

struct Vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;

    Vec3() {}
    Vec3(float x, float y, float z) : x(x), y(y), z(z) {}

    Vec3 operator-(const Vec3& o) const { return Vec3(x - o.x, y - o.y, z - o.z); }
    Vec3 operator+(const Vec3& o) const { return Vec3(x + o.x, y + o.y, z + o.z); }
    Vec3 operator*(float s) const { return Vec3(x * s, y * s, z * s); }

    // Exact equality. Used by binding's Sync mode to decide whether a value
    // changed since last frame. Exact, not epsilon-based: a value that changed
    // by 0.000001 has changed, and pretending otherwise would let a slow drift
    // go unnoticed. Callers that want tolerance should compare themselves.
    bool operator==(const Vec3& o) const { return x == o.x && y == o.y && z == o.z; }
    bool operator!=(const Vec3& o) const { return !(*this == o); }

    float dot(const Vec3& o) const { return x * o.x + y * o.y + z * o.z; }

    Vec3 cross(const Vec3& o) const {
        return Vec3(
            y * o.z - z * o.y,
            z * o.x - x * o.z,
            x * o.y - y * o.x
        );
    }

    float length() const { return std::sqrt(dot(*this)); }

    // Unit-length copy. Guarded against zero length so a degenerate vector
    // (e.g. look direction == up direction) does not produce NaNs silently.
    Vec3 normalised() const {
        float len = length();
        if (len < 1e-6f) return Vec3(0.0f, 0.0f, 0.0f);
        return Vec3(x / len, y / len, z / len);
    }
};

struct Mat4 {
    float m[16] = {
        1,0,0,0,
        0,1,0,0,
        0,0,1,0,
        0,0,0,1
    };

    // Column-major element access.
    float& at(int col, int row) { return m[col * 4 + row]; }
    float  at(int col, int row) const { return m[col * 4 + row]; }

    static Mat4 identity() { return Mat4(); }

    static Mat4 translation(const Vec3& t) {
        Mat4 r;
        r.at(3, 0) = t.x;
        r.at(3, 1) = t.y;
        r.at(3, 2) = t.z;
        return r;
    }

    static Mat4 scale(const Vec3& s) {
        Mat4 r;
        r.at(0, 0) = s.x;
        r.at(1, 1) = s.y;
        r.at(2, 2) = s.z;
        return r;
    }

    // Standard perspective projection, column-major.
    //   fovYRadians: vertical field of view
    //   aspect:      width / height
    //   zNear/zFar:  must both be positive, zNear < zFar
    static Mat4 perspective(float fovYRadians, float aspect, float zNear, float zFar) {
        Mat4 r;
        float f = 1.0f / std::tan(fovYRadians * 0.5f);

        r.at(0, 0) = f / aspect;
        r.at(1, 1) = f;
        r.at(2, 2) = (zFar + zNear) / (zNear - zFar);
        r.at(2, 3) = -1.0f;
        r.at(3, 2) = (2.0f * zFar * zNear) / (zNear - zFar);
        r.at(3, 3) = 0.0f;
        return r;
    }

    // View matrix: places the world relative to a camera at `eye` looking at
    // `target`. This is the inverse of the camera's own transform, built
    // directly from an orthonormal basis (right, up, forward).
    static Mat4 lookAt(const Vec3& eye, const Vec3& target, const Vec3& up) {
        Vec3 forward = (target - eye).normalised();   // direction the camera looks
        Vec3 right   = forward.cross(up).normalised();
        Vec3 trueUp  = right.cross(forward);          // re-orthogonalised up

        Mat4 r;
        // Rotation part: rows are the basis vectors (transposed into columns).
        r.at(0, 0) = right.x;    r.at(1, 0) = right.y;    r.at(2, 0) = right.z;
        r.at(0, 1) = trueUp.x;   r.at(1, 1) = trueUp.y;   r.at(2, 1) = trueUp.z;
        r.at(0, 2) = -forward.x; r.at(1, 2) = -forward.y; r.at(2, 2) = -forward.z;

        // Translation part: -basis * eye.
        r.at(3, 0) = -right.dot(eye);
        r.at(3, 1) = -trueUp.dot(eye);
        r.at(3, 2) =  forward.dot(eye);
        return r;
    }

    // Matrix multiply, column-major: result = a * b.
    // Written out rather than looped so the index arithmetic is visible.
    Mat4 operator*(const Mat4& b) const {
        Mat4 r;
        for (int col = 0; col < 4; ++col) {
            for (int row = 0; row < 4; ++row) {
                float sum = 0.0f;
                for (int k = 0; k < 4; ++k) {
                    sum += at(k, row) * b.at(col, k);
                }
                r.at(col, row) = sum;
            }
        }
        return r;
    }

    // Exact element-wise equality, for binding's Sync mode. Exact for the same
    // reason as Vec3: a matrix that changed has changed.
    bool operator==(const Mat4& o) const {
        for (int i = 0; i < 16; ++i) {
            if (m[i] != o.m[i]) return false;
        }
        return true;
    }
    bool operator!=(const Mat4& o) const { return !(*this == o); }
};
