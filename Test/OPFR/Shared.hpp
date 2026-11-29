
#pragma once

// ---------------------------------------------------------------------------
// Shared.hpp - geometry and shading shared by EVERY renderer.
// ---------------------------------------------------------------------------
// WHY THIS FILE DECIDES THE WHOLE EXPERIMENT:
// if OPFR and Forward+ shade with different code, a timing difference is as
// likely to be the shader as the architecture. So the lighting model, the
// material model and the meshes all live here and every renderer includes them.
// The only thing that differs between renderers is HOW objects and lights are
// submitted, which is exactly what is being measured.
//
// THE LIGHTING MODEL IS THE VERIFIED CLOSED FORM, not an approximation. A light
// is a segment a->b with power spread along its LENGTH, evaluated by the
// antiderivative of the irradiance integral, split at the cosine zero-crossing.
// A point light is the L->0 limit of the same function, so one code path covers
// sphere and capsule lights and neither is special-cased. Derivation and
// verification (400k-step quadrature, 8 cases) are in the session notes.
//
// WHY MESHES ARE GENERATED HERE:
// a cube and a sphere are enough to tell the scenes apart, and generating them
// keeps the test asset-free. Normals are per-face on the cube on purpose - a
// smoothed cube shades like a blob and hides light falloff along an edge.

#include "Gpu.hpp"
#include "Scene.hpp"

#include <string>
#include <vector>

namespace Prime::OPFR::Shared {

    // ---- GLSL prelude ----------------------------------------------------
    // Prepended to every shader. One place for the light struct, the integral,
    // and the material function, so a renderer cannot quietly fork the maths.
    extern const char* const kPrelude;

    // The vertex shader every renderer uses: VP transform, world position,
    // world normal, vertex colour. Object transform arrives as an instanced
    // mat4 (locations 2..5) so one draw can cover a whole batch.
    extern const char* const kVertex;

    // ---- meshes ----------------------------------------------------------
    // A CPU-side mesh: interleaved position/normal/colour, plus indices.
    struct MeshData {
        std::vector<float> vertices;   // 9 floats per vertex
        std::vector<uint32_t> indices;
        float radius = 0.0f;           // bounding sphere, for culling
    };

    MeshData MakeCube(float size);
    MeshData MakeSphere(int rings, int segments, float radius);

    // Uploads a mesh. Returns the VAO and the index count. The VAO is bound
    // before the index buffer on purpose - GL_ELEMENT_ARRAY_BUFFER is VAO
    // state, and binding it first sends it to VAO 0 (measured bug).
    //
    // The VBO and IBO handles are kept so they can be DELETED. A VAO does not
    // own its buffers: deleting the VAO alone leaks both, and the harness
    // creates a fresh pair every run.
    struct Mesh {
        GLuint vao = 0;
        GLuint vbo = 0;
        GLuint ibo = 0;
        GLuint indexCount = 0;
    };
    Mesh Upload(const MeshData& data);
    void Destroy(Mesh& m);

    // ---- the light store -------------------------------------------------
    // CPU mirror of the GPU light struct. std140 layout: the float4s are
    // padded so vec3 members cannot straddle a 16-byte boundary, which is the
    // classic std140 trap that silently shifts every field after it.
    struct LightGpu {
        float ax, ay, az, power;      // segment start + total power
        float bx, by, bz, radius;     // segment end + tube radius
        float r, g, b, pad;
    };
    std::vector<LightGpu> PackLights(const std::vector<Light>& lights);

    // ---- per-object GPU record ------------------------------------------
    // SoA-friendly, but kept as one struct because the counts here (thousands)
    // are far below where SoA would matter, and one struct keeps the shader
    // readable. 64 bytes: one cache line per object.
    struct ObjectGpu {
        float model[16];              // column-major world matrix
        float colour[3];
        float radius;
        uint32_t id;
        uint32_t flags;
        uint32_t pad0, pad1;
    };
    std::vector<ObjectGpu> PackObjects(const std::vector<Object>& objects);

    // ---- light evaluation on the CPU ------------------------------------
    // The same integral in C++, used by the harness to check that a renderer
    // actually lit a pixel rather than guessing from the image. Keeping both
    // versions next to each other is how a GLSL/C++ drift gets caught.
    float Irradiance(const Light& light, Vec3 point, Vec3 normal);

    // ---- light reach ----------------------------------------------------
    // How far a light's influence extends, for culling. The tube radius alone is
    // NOT enough: the integral falls off as 1/d^2, so a light still contributes
    // well beyond its radius. Using only the radius culled nearly every light
    // out of every tile (measured: mean 0.0 lights per tile on S1, so the tiled
    // renderers drew a black frame).
    //
    // The falloff distance is derived from the power: irradiance at distance d
    // is about power/d^2, so a light is considered to reach until it falls under
    // a fixed floor. Clamped so a tiny light still reaches a sensible distance
    // and a huge one does not swallow the screen.
    float LightReach(const Light& light);

}
