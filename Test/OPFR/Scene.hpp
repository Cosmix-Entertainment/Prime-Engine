
#pragma once

// ---------------------------------------------------------------------------
// Scene.hpp - the benchmark scenes, shared by every renderer.
// ---------------------------------------------------------------------------
// WHY SHARED AND DETERMINISTIC:
// the whole point of the harness is comparing renderers, so each renderer must
// see byte-identical input. The scene is generated from a fixed seed, never from
// wall-clock time, and nothing in it depends on which renderer is running.
//
// WHY THESE SEVEN LAYOUTS:
// they are the spec's S1-S7, chosen to separate the cases OPFR is supposed to win
// from the ones it is supposed to lose. S1 (separated grid) is its best case and
// S2 (dense overlap) its worst, so a result that only shows S1 is not a result.
//
// WHY THE OBJECTS CARRY A RADIUS:
// every renderer needs a culling bound, and the footprint stage needs a bound to
// project. Storing it per object means the value is computed once from the mesh
// scale rather than recomputed by each renderer differently.

#include <cmath>
#include <cstdint>
#include <vector>

namespace Prime::OPFR {

    // ---- minimal math ----------------------------------------------------
    // A full math library is out of scope; these are the few operations the
    // harness needs. Kept here so Scene and the renderers agree on types.
    struct Vec3 { float x = 0, y = 0, z = 0; };

    inline Vec3 operator+(Vec3 a, Vec3 b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
    inline Vec3 operator-(Vec3 a, Vec3 b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
    inline Vec3 operator*(Vec3 a, float s) { return { a.x * s, a.y * s, a.z * s }; }
    inline float Dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
    inline Vec3 Cross(Vec3 a, Vec3 b) {
        return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x };
    }
    inline float Length(Vec3 a) { return std::sqrt(Dot(a, a)); }
    inline Vec3 Normalise(Vec3 a) {
        float l = Length(a);
        return l > 0.0f ? a * (1.0f / l) : Vec3{};
    }

    // 4x4 column-major matrix, matching GLSL's layout so the same array uploads
    // without a transpose.
    struct Mat4 { float m[16] = {}; };
    Mat4 Perspective(float fovYDegrees, float aspect, float nearZ, float farZ);
    Mat4 LookAt(Vec3 eye, Vec3 target, Vec3 up);
    Mat4 Multiply(const Mat4& a, const Mat4& b);

    // ---- camera ----------------------------------------------------------
    // A fixed camera per scene: a moving camera would make two renderers see
    // different geometry even with the same seed.
    struct Camera {
        Vec3 eye{ 0, 6, 14 };
        Vec3 target{ 0, 0, 0 };
        float fovYDegrees = 60.0f;
        float nearZ = 0.1f, farZ = 200.0f;
        Mat4 ViewProjection(int width, int height) const;
    };

    // ---- objects ---------------------------------------------------------
    enum ObjectFlag : uint32_t {
        FLAG_OPAQUE = 1u << 0,
        FLAG_ALPHA = 1u << 1,       // alpha-tested: renders after opaque, writes depth
        FLAG_TRANSPARENT = 1u << 2, // excluded from opaque partitioning
        FLAG_STATIC = 1u << 3,
        FLAG_LARGE = 1u << 4,       // screen-spanning: goes to the background layer
    };

    enum MeshKind : uint32_t { MESH_CUBE = 0, MESH_SPHERE = 1 };

    struct Object {
        Vec3 position;
        float scale = 1.0f;
        Vec3 colour{ 0.6f, 0.6f, 0.6f };
        uint32_t mesh = MESH_CUBE;
        uint32_t flags = FLAG_OPAQUE;
        float radius = 0.0f;   // bounding sphere in world units
        Vec3 velocity;         // non-zero only in the moving scene
    };

    // ---- lights ----------------------------------------------------------
    // A light is a SEGMENT with a radius. a==b is a point/sphere light; a!=b is
    // a capsule/tube. One representation covers both, which is why the shader
    // needs only the segment integral.
    struct Light {
        Vec3 a, b;
        float radius = 0.25f;
        Vec3 colour{ 1, 1, 1 };
        float power = 1.0f;
    };

    // ---- scene -----------------------------------------------------------
    enum SceneKind { S1_SEPARATED = 1, S2_DENSE, S3_MOVING, S4_LIGHTS, S5_TRANSPARENT,
                     S6_OCCLUDED, S7_MIXED };

    struct Scene {
        std::vector<Object> objects;
        std::vector<Light> lights;
        Camera camera;
        SceneKind kind = S1_SEPARATED;
        uint32_t seed = 1;
    };

    // Builds a scene deterministically. Same kind+seed always gives the same
    // scene, so a number recorded today can be reproduced tomorrow.
    Scene BuildScene(SceneKind kind, uint32_t seed, int objectBudget);

    // Advances the moving scene by dt seconds. A no-op for static scenes.
    void Animate(Scene& scene, float dt);

}
