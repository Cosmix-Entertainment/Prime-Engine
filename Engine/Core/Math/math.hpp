
#pragma once

// ---------------------------------------------------------------------------
// Core/Math/math.hpp - vectors and matrices.
// ---------------------------------------------------------------------------
// WHY THIS IS UNDER Core AND NOT Rendering:
// maths is not a rendering concept. Transforms use it, input uses it, 2D will
// use it. Rendering depends on maths; it does not own it.
//
// WHY COLUMN-MAJOR:
// GLSL expects column-major and takes a matrix as a flat array without a
// transpose flag. Storing it that way means the same bytes upload directly -
// m[col * 4 + row]. Storing row-major would need a transpose on every upload,
// and one forgotten transpose is a silently wrong image.
//
// WHY FLOATS:
// these are GPU-facing values. double precision buys nothing here and costs
// twice the upload.
//
// WHY SO FEW OPERATIONS:
// everything below is used by a caller somewhere in the engine. Anything that
// is not used yet stays out until something needs it - a maths library that
// grows ahead of its callers is how a tree stops being readable.

#include <cmath>

namespace Prime::Math {

    constexpr float kPi = 3.14159265358979f;

    inline float Radians(float degrees) { return degrees * (kPi / 180.0f); }

    // ---- Vec2 ------------------------------------------------------------
    // 2D positions, UVs, screen-space sizes.
    struct Vec2 {
        float x = 0, y = 0;
    };

    inline Vec2 operator+(Vec2 a, Vec2 b) { return { a.x + b.x, a.y + b.y }; }
    inline Vec2 operator-(Vec2 a, Vec2 b) { return { a.x - b.x, a.y - b.y }; }
    inline Vec2 operator*(Vec2 a, float s) { return { a.x * s, a.y * s }; }
    inline float Dot(Vec2 a, Vec2 b) { return a.x * b.x + a.y * b.y; }
    inline float Length(Vec2 a) { return std::sqrt(Dot(a, a)); }
    // Guarded: a zero-length vector normalises to zero rather than to NaN.
    inline Vec2 Normalise(Vec2 a) {
        float l = Length(a);
        return l > 0.0f ? a * (1.0f / l) : Vec2{};
    }

    // ---- Vec3 ------------------------------------------------------------
    // Positions, directions, scales, normals, colours.
    struct Vec3 {
        float x = 0, y = 0, z = 0;
    };

    inline Vec3 operator+(Vec3 a, Vec3 b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
    inline Vec3 operator-(Vec3 a, Vec3 b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
    inline Vec3 operator*(Vec3 a, float s) { return { a.x * s, a.y * s, a.z * s }; }
    inline Vec3 operator-(Vec3 a) { return { -a.x, -a.y, -a.z }; }
    inline float Dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
    inline Vec3 Cross(Vec3 a, Vec3 b) {
        return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x };
    }
    inline float Length(Vec3 a) { return std::sqrt(Dot(a, a)); }
    inline Vec3 Normalise(Vec3 a) {
        float l = Length(a);
        return l > 0.0f ? a * (1.0f / l) : Vec3{};
    }

    // ---- Vec4 ------------------------------------------------------------
    // Homogeneous positions, and what a Mat4 transforms into.
    struct Vec4 {
        float x = 0, y = 0, z = 0, w = 0;
    };

    inline Vec4 operator+(Vec4 a, Vec4 b) { return { a.x + b.x, a.y + b.y, a.z + b.z, a.w + b.w }; }

    // ---- Mat4 ------------------------------------------------------------
    // Column-major: m[col * 4 + row]. See the header note for why.
    struct Mat4 {
        float m[16] = {};

        static Mat4 Identity() {
            Mat4 r;
            r.m[0] = r.m[5] = r.m[10] = r.m[15] = 1.0f;
            return r;
        }
    };

    // a then b, as in b * a - the rightmost transform is applied first, which is
    // what makes parent-then-child composition read the same way it computes.
    inline Mat4 operator*(const Mat4& b, const Mat4& a) {
        Mat4 out;
        for (int col = 0; col < 4; col++) {
            for (int row = 0; row < 4; row++) {
                float sum = 0.0f;
                for (int k = 0; k < 4; k++) sum += b.m[k * 4 + row] * a.m[col * 4 + k];
                out.m[col * 4 + row] = sum;
            }
        }
        return out;
    }

    inline Vec4 operator*(const Mat4& a, Vec4 v) {
        return {
            a.m[0] * v.x + a.m[4] * v.y + a.m[8]  * v.z + a.m[12] * v.w,
            a.m[1] * v.x + a.m[5] * v.y + a.m[9]  * v.z + a.m[13] * v.w,
            a.m[2] * v.x + a.m[6] * v.y + a.m[10] * v.z + a.m[14] * v.w,
            a.m[3] * v.x + a.m[7] * v.y + a.m[11] * v.z + a.m[15] * v.w
        };
    }

    inline Vec3 TransformPoint(const Mat4& a, Vec3 p) {
        Vec4 r = a * Vec4{ p.x, p.y, p.z, 1.0f };
        // Perspective divide: only meaningful when w != 1, which happens after a
        // projection. Guarded so a w of 0 cannot produce infinities.
        float w = r.w != 0.0f ? r.w : 1.0f;
        return { r.x / w, r.y / w, r.z / w };
    }

    inline Vec3 TransformDirection(const Mat4& a, Vec3 d) {
        // w = 0, so translation does not apply - a direction has no position.
        Vec4 r = a * Vec4{ d.x, d.y, d.z, 0.0f };
        return { r.x, r.y, r.z };
    }

    // ---- composition -----------------------------------------------------
    // Position, then rotation (Euler XYZ in radians), then scale - the standard
    // order, so scale does not skew a rotated object.
    inline Mat4 Compose(Vec3 position, Vec3 rotationRadians, Vec3 scale) {
        float cx = std::cos(rotationRadians.x), sx = std::sin(rotationRadians.x);
        float cy = std::cos(rotationRadians.y), sy = std::sin(rotationRadians.y);
        float cz = std::cos(rotationRadians.z), sz = std::sin(rotationRadians.z);

        Mat4 r;
        // R = Rz * Ry * Rx, expanded column-major.
        r.m[0]  = cy * cz;
        r.m[1]  = sx * sy * cz + cx * sz;
        r.m[2]  = -cx * sy * cz + sx * sz;
        r.m[4]  = -cy * sz;
        r.m[5]  = -sx * sy * sz + cx * cz;
        r.m[6]  = cx * sy * sz + sx * cz;
        r.m[8]  = sy;
        r.m[9]  = -sx * cy;
        r.m[10] = cx * cy;
        r.m[15] = 1.0f;

        // Scale first (columns 0-2), then translation into column 3.
        r.m[0] *= scale.x; r.m[1] *= scale.x; r.m[2]  *= scale.x;
        r.m[4] *= scale.y; r.m[5] *= scale.y; r.m[6]  *= scale.y;
        r.m[8] *= scale.z; r.m[9] *= scale.z; r.m[10] *= scale.z;

        r.m[12] = position.x;
        r.m[13] = position.y;
        r.m[14] = position.z;

        return r;
    }

    // ---- camera ----------------------------------------------------------
    // Right-handed, looking down -Z, depth mapped to 0..1 (GL convention).
    inline Mat4 Perspective(float fovYDegrees, float aspect, float nearZ, float farZ) {
        Mat4 out;
        float f = 1.0f / std::tan(Radians(fovYDegrees) * 0.5f);
        out.m[0] = f / aspect;
        out.m[5] = f;
        out.m[10] = (farZ + nearZ) / (nearZ - farZ);
        out.m[11] = -1.0f;
        out.m[14] = (2.0f * farZ * nearZ) / (nearZ - farZ);
        return out;
    }

    inline Mat4 LookAt(Vec3 eye, Vec3 target, Vec3 up) {
        Vec3 f = Normalise(target - eye);   // forward
        Vec3 s = Normalise(Cross(f, up));   // right
        Vec3 u = Cross(s, f);               // true up, orthogonal to f and s

        Mat4 out;
        out.m[0] = s.x;  out.m[4] = s.y;  out.m[8]  = s.z;
        out.m[1] = u.x;  out.m[5] = u.y;  out.m[9]  = u.z;
        out.m[2] = -f.x; out.m[6] = -f.y; out.m[10] = -f.z;
        out.m[12] = -Dot(s, eye);
        out.m[13] = -Dot(u, eye);
        out.m[14] = Dot(f, eye);
        out.m[15] = 1.0f;
        return out;
    }

}
