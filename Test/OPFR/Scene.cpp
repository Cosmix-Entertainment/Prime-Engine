
#include "Scene.hpp"

#include <cmath>

namespace Prime::OPFR {

    // ---- deterministic PRNG ----------------------------------------------
    // xorshift32: 5 lines, no library, and identical on every machine. A
    // std::mt19937 would also be deterministic, but its stream differs between
    // implementations, so a scene recorded today might not reproduce elsewhere.
    struct Rng {
        uint32_t state;
        explicit Rng(uint32_t seed) : state(seed ? seed : 0x9E3779B9u) {}
        uint32_t Next() {
            state ^= state << 13;
            state ^= state >> 17;
            state ^= state << 5;
            return state;
        }
        // Uniform in [0,1). 24 bits of mantissa is plenty for placement.
        float Unit() { return (Next() >> 8) * (1.0f / 16777216.0f); }
        float Range(float lo, float hi) { return lo + (hi - lo) * Unit(); }
    };

    // ---- matrices --------------------------------------------------------
    Mat4 Perspective(float fovYDegrees, float aspect, float nearZ, float farZ) {
        Mat4 out;
        float f = 1.0f / std::tan(fovYDegrees * 0.5f * 3.14159265358979f / 180.0f);
        out.m[0] = f / aspect;
        out.m[5] = f;
        out.m[10] = (farZ + nearZ) / (nearZ - farZ);
        out.m[11] = -1.0f;
        out.m[14] = (2.0f * farZ * nearZ) / (nearZ - farZ);
        return out;
    }

    Mat4 LookAt(Vec3 eye, Vec3 target, Vec3 up) {
        Vec3 f = Normalise(target - eye);   // forward
        Vec3 s = Normalise(Cross(f, up));   // right
        Vec3 u = Cross(s, f);               // true up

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

    Mat4 Multiply(const Mat4& a, const Mat4& b) {
        Mat4 out;
        for (int col = 0; col < 4; col++) {
            for (int row = 0; row < 4; row++) {
                float sum = 0.0f;
                for (int k = 0; k < 4; k++) sum += a.m[k * 4 + row] * b.m[col * 4 + k];
                out.m[col * 4 + row] = sum;
            }
        }
        return out;
    }

    Mat4 Camera::ViewProjection(int width, int height) const {
        float aspect = height > 0 ? (float)width / (float)height : 1.0f;
        return Multiply(Perspective(fovYDegrees, aspect, nearZ, farZ),
                        LookAt(eye, target, Vec3{ 0, 1, 0 }));
    }

    // ---- scene generation ------------------------------------------------
    // Every scene fills a box in front of the camera, so nothing starts off
    // screen and each scene's cost is geometry, not frustum luck.
    static void FillGrid(Scene& s, Rng& rng, int count, float spacing, float jitter) {
        // A cube-rooted grid keeps the object density constant as the budget
        // grows: a flat grid would spread objects into a plane at large counts
        // and every object would overlap every other.
        int side = (int)std::ceil(std::cbrt((float)count));
        if (side < 1) side = 1;

        int made = 0;
        for (int x = 0; x < side && made < count; x++) {
            for (int y = 0; y < side && made < count; y++) {
                for (int z = 0; z < side && made < count; z++) {
                    Object o;
                    o.position = Vec3{
                        (x - side * 0.5f) * spacing + rng.Range(-jitter, jitter),
                        (y - side * 0.5f) * spacing + rng.Range(-jitter, jitter),
                        (z - side * 0.5f) * spacing + rng.Range(-jitter, jitter)
                    };
                    o.scale = rng.Range(0.25f, 0.6f);
                    o.radius = o.scale * 0.9f;   // cube half-diagonal plus slack
                    o.mesh = (rng.Next() & 1u) ? MESH_SPHERE : MESH_CUBE;
                    o.colour = Vec3{ rng.Range(0.3f, 0.9f), rng.Range(0.3f, 0.9f), rng.Range(0.3f, 0.9f) };
                    o.flags = FLAG_OPAQUE | FLAG_STATIC;
                    s.objects.push_back(o);
                    made++;
                }
            }
        }
    }

    static void AddLights(Scene& s, Rng& rng, int count) {
        for (int i = 0; i < count; i++) {
            Light l;
            // Half the lights are capsules: the shape OPFR exists to support, so
            // a light scene that is all points would not exercise it.
            Vec3 base{ rng.Range(-7, 7), rng.Range(0.5f, 4.0f), rng.Range(-7, 7) };
            l.a = base;
            if (rng.Next() & 1u) {
                l.b = base + Vec3{ rng.Range(-2, 2), rng.Range(-1, 1), rng.Range(-2, 2) };
            } else {
                l.b = base;
            }
            l.radius = rng.Range(0.08f, 0.25f);
            l.colour = Vec3{ rng.Range(0.4f, 1.0f), rng.Range(0.4f, 1.0f), rng.Range(0.4f, 1.0f) };
            l.power = rng.Range(0.6f, 2.5f);
            s.lights.push_back(l);
        }
    }

    Scene BuildScene(SceneKind kind, uint32_t seed, int objectBudget) {
        Scene s;
        s.kind = kind;
        s.seed = seed;
        Rng rng(seed);

        // A couple of lights everywhere, so no scene is pitch black and every
        // renderer is shading something. S4 gets its own huge count on top.
        AddLights(s, rng, 6);

        switch (kind) {
            case S1_SEPARATED:
                // Best case: small, spread out, minimal footprint overlap.
                FillGrid(s, rng, objectBudget, 1.6f, 0.08f);
                break;

            case S2_DENSE:
                // Worst case: tight packing so footprints stack. Spacing below
                // the object size makes neighbours overlap on screen.
                FillGrid(s, rng, objectBudget, 0.55f, 0.10f);
                break;

            case S3_MOVING:
                // Same as S1 plus motion, so partitioning has to recompute every
                // frame and the cost shows up rather than being amortised.
                FillGrid(s, rng, objectBudget, 1.6f, 0.08f);
                for (Object& o : s.objects) {
                    o.velocity = Vec3{ rng.Range(-0.6f, 0.6f), rng.Range(-0.3f, 0.3f), rng.Range(-0.6f, 0.6f) };
                    o.flags &= ~FLAG_STATIC;
                }
                break;

            case S4_LIGHTS:
                // Few objects, thousands of lights: isolates the light store.
                FillGrid(s, rng, objectBudget / 8 > 8 ? objectBudget / 8 : 8, 2.4f, 0.1f);
                AddLights(s, rng, 2000);
                break;

            case S5_TRANSPARENT:
                FillGrid(s, rng, objectBudget, 1.2f, 0.1f);
                // Every third object is transparent: enough to make the
                // transparency path the dominant cost without hiding the opaque
                // geometry behind it.
                for (size_t i = 0; i < s.objects.size(); i += 3) {
                    s.objects[i].flags = FLAG_TRANSPARENT;
                }
                break;

            case S6_OCCLUDED:
                FillGrid(s, rng, objectBudget, 1.2f, 0.1f);
                // A large object at the front: it must land in the background
                // layer and must not be partitioned against everything else.
                {
                    Object wall;
                    wall.position = Vec3{ 0, 2.0f, -6.0f };
                    wall.scale = 12.0f;
                    wall.radius = 12.0f;
                    wall.colour = Vec3{ 0.35f, 0.35f, 0.4f };
                    wall.flags = FLAG_OPAQUE | FLAG_STATIC | FLAG_LARGE;
                    s.objects.push_back(wall);
                }
                break;

            case S7_MIXED:
            default:
                // A bit of everything: the "is it usable in a real scene" case.
                FillGrid(s, rng, objectBudget, 1.1f, 0.15f);
                for (size_t i = 0; i < s.objects.size(); i += 5) s.objects[i].flags = FLAG_TRANSPARENT;
                for (size_t i = 1; i < s.objects.size(); i += 7) s.objects[i].flags = FLAG_ALPHA;
                AddLights(s, rng, 60);
                {
                    Object wall;
                    wall.position = Vec3{ 0, 2.0f, -8.0f };
                    wall.scale = 14.0f;
                    wall.radius = 14.0f;
                    wall.colour = Vec3{ 0.3f, 0.3f, 0.35f };
                    wall.flags = FLAG_OPAQUE | FLAG_STATIC | FLAG_LARGE;
                    s.objects.push_back(wall);
                }
                break;
        }

        // Frame the scene: pull the camera back so the whole grid fits. Without
        // this a large budget overflows the viewport and the object count stops
        // mattering, because most of it is off screen.
        float extent = 0.0f;
        for (const Object& o : s.objects) extent = std::max(extent, Length(o.position));
        s.camera.eye = Vec3{ 0, extent * 0.55f + 4.0f, extent * 1.9f + 8.0f };
        s.camera.target = Vec3{ 0, 0, 0 };
        s.camera.farZ = extent * 4.0f + 60.0f;

        return s;
    }

    void Animate(Scene& scene, float dt) {
        if (scene.kind != S3_MOVING) return;

        for (Object& o : scene.objects) {
            o.position = o.position + o.velocity * dt;
            // Bounce inside the same box the scene was built in, so the objects
            // never wander out of view and the cost stays constant per frame.
            const float limit = 9.0f;
            if (o.position.x < -limit || o.position.x > limit) o.velocity.x = -o.velocity.x;
            if (o.position.y < -limit || o.position.y > limit) o.velocity.y = -o.velocity.y;
            if (o.position.z < -limit || o.position.z > limit) o.velocity.z = -o.velocity.z;
        }
    }

}
