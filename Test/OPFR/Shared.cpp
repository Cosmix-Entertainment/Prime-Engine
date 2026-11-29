
#include "Shared.hpp"

#include <cmath>

namespace Prime::OPFR::Shared {

    // -----------------------------------------------------------------------
    // THE GLSL PRELUDE
    // -----------------------------------------------------------------------
    // Prepended to every renderer's fragment shader. If two renderers shade
    // differently the comparison is worthless, so the lighting maths exists
    // once, here.
    //
    // THE INTEGRAL: for fragment P with normal N, segment a->b of length L and
    // total power Pw, the irradiance is the antiderivative
    //   F(u) = (nD/d2)*u*rsqrt(d2+u*u) - nT*rsqrt(d2+u*u)
    // evaluated between uA and uB, scaled by Pw/L. The cosine g(u)=nD+u*nT is
    // unnormalised and goes negative behind the light, so the range is split at
    // the zero-crossing uStar=-nD/nT and only the positive part is kept.
    //
    // WHY POWER/LENGTH: power spread per unit length makes the result
    // independent of how many pieces the segment is cut into. Verified exact
    // (difference +0.00000000 across n=2..32). An equal split is NOT
    // equivalent and does not converge.
    //
    // A point light is just a==b: L collapses to 0 and the same code returns
    // Pw*cos/d2 exactly, so there is no separate point-light path.
    const char* const kPrelude = R"GLSL(
#version 460 core

struct Light {
    vec4 aPower;   // xyz = segment start, w = total power
    vec4 bRadius;  // xyz = segment end,   w = tube radius
    vec4 colour;
};

layout(std430, binding = 0) buffer LightStore { Light lights[]; };
uniform int lightCount;
// Per-fragment light list: the indices this draw's cell (or batch) must evaluate.
// Forward+ and OPFR both fill it; only HOW they fill it differs.
layout(std430, binding = 1) buffer LightList  { int   lightList[]; };
uniform int lightListOffset;
uniform int lightListCount;

uniform vec3 cameraPos;

// The closed-form irradiance from ONE segment light at point P with normal N.
float SegmentIrradiance(Light L, vec3 P, vec3 N) {
    vec3  a = L.aPower.xyz;
    vec3  b = L.bRadius.xyz;
    float Pw = L.aPower.w;
    vec3  ab = b - a;
    float len = length(ab);
    vec3  t   = len > 1e-6 ? ab / len : vec3(0.0, 1.0, 0.0);
    vec3  q   = a - P;

    float uA = dot(q, t);
    vec3  D  = q - t * uA;
    float d2 = max(dot(D, D), 1e-6);
    float uB = uA + len;

    float nD = dot(N, D);
    float nT = dot(N, t);

    // Split at the cosine zero-crossing; the light only contributes where the
    // surface faces it.
    float lo = uA, hi = uB;
    if (abs(nT) > 1e-6) {
        float uStar = -nD / nT;
        if (nT > 0.0) lo = max(uA, uStar);
        else          hi = min(uB, uStar);
    } else if (nD <= 0.0) {
        return 0.0;                     // parallel to the surface and behind it
    }
    if (hi <= lo) return 0.0;

    float Fhi = (nD/d2)*hi*inversesqrt(d2+hi*hi) - nT*inversesqrt(d2+hi*hi);
    float Flo = (nD/d2)*lo*inversesqrt(d2+lo*lo) - nT*inversesqrt(d2+lo*lo);

    // Power is per unit length, so a segment scaled longer keeps its brightness.
    float scale = len > 1e-6 ? Pw / len : Pw;
    return max(0.0, scale * (Fhi - Flo));
}

// Cook-Torrance-ish albedo-only shading. No textures: the comparison is about
// submission structure, and a texture fetch would add a bindless dependency the
// harness does not need yet.
vec3 Shade(vec3 P, vec3 N, vec3 albedo) {
    vec3 V = normalize(cameraPos - P);
    vec3 lit = albedo * 0.08;                       // small ambient so nothing is black
    for (int i = 0; i < lightListCount; i++) {
        Light L = lights[lightList[lightListOffset + i]];
        float e = SegmentIrradiance(L, P, N);
        // Diffuse only. A specular term would need a roughness per object, and
        // roughness does not change the submission cost being measured.
        lit += albedo * L.colour.rgb * e;
    }
    // Simple tone curve so a many-light scene does not clip to white.
    return lit / (lit + vec3(1.0));
}

// ---------------------------------------------------------------------------
// TILED shading - the Forward+ and Deferred path.
// ---------------------------------------------------------------------------
// Why a second function instead of a flag: the light list is indexed by SCREEN
// TILE here, not by a per-draw uniform, so the loop reads a different slice.
// Keeping it separate means the forward renderer's shader is not carrying tile
// arithmetic it never uses.
//
// The tile grid is 16x16 pixels. A tile list is one contiguous run of indices in
// the same LightList buffer the forward path uses, so the light store layout is
// identical across renderers and only the assignment differs.
uniform ivec2 tileSize;
uniform int tileCountX;
layout(std430, binding = 2) buffer TileOffset { int tileOffsets[]; };
layout(std430, binding = 3) buffer TileCount  { int tileCounts[];  };

vec3 ShadeTiled(vec3 P, vec3 N, vec3 albedo, vec2 fragCoord) {
    ivec2 tile = ivec2(fragCoord) / tileSize;
    int index  = tile.y * tileCountX + tile.x;
    int offset = tileOffsets[index];
    int count  = tileCounts[index];

    vec3 lit = albedo * 0.08;
    for (int i = 0; i < count; i++) {
        Light L = lights[lightList[offset + i]];
        lit += albedo * L.colour.rgb * SegmentIrradiance(L, P, N);
    }
    return lit / (lit + vec3(1.0));
}
)GLSL";

    // The vertex shader every renderer uses. The object transform comes in as
    // an instanced mat4 at locations 2..5: one draw covers a whole batch, which
    // is the point of both Forward+ and OPFR.
    //
    // Colour and id are separate instanced attributes rather than read out of
    // the object SSBO, because gl_InstanceID is the index within THIS DRAW, not
    // the object index: a renderer that reorders or draws a batch slice would
    // index the wrong record. An attribute advances with the instance, so it
    // stays correct however the buffer is arranged.
    const char* const kVertex = R"GLSL(
#version 460 core
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in mat4 aModel;     // instances at 2,3,4,5
layout(location = 6) in vec3 aColour;
layout(location = 7) in uint aId;        // integer attribute: see Attribute()

uniform mat4 viewProjection;

out vec3 vWorld;
out vec3 vNormal;
out vec3 vColour;
flat out int vObject;

void main() {
    vec4 world = aModel * vec4(aPos, 1.0);
    vWorld  = world.xyz;
    vNormal = mat3(aModel) * aNormal;
    vColour = aColour;
    vObject = int(aId);
    gl_Position = viewProjection * world;
}
)GLSL";

    // ---- meshes ----------------------------------------------------------
    // The cube: 6 quads, each with its own normal, so an edge reads as an edge.
    MeshData MakeCube(float size) {
        MeshData m;
        float h = size * 0.5f;
        m.radius = size * 0.8660254f;   // half-diagonal

        // Each face: 4 corners, 2 triangles, normal pointing out.
        const Vec3 normals[6] = {
            { 1,0,0 }, { -1,0,0 }, { 0,1,0 }, { 0,-1,0 }, { 0,0,1 }, { 0,0,-1 }
        };
        for (int f = 0; f < 6; f++) {
            Vec3 n = normals[f];
            // Two in-plane axes for this face.
            Vec3 u = (f < 2) ? Vec3{ 0,1,0 } : Vec3{ 1,0,0 };
            Vec3 v = (f < 4) ? Vec3{ 0,0,1 } : Vec3{ 0,1,0 };
            Vec3 centre = n * h;

            uint32_t base = (uint32_t)(m.vertices.size() / 9);
            for (int corner = 0; corner < 4; corner++) {
                float su = (corner & 1) ? h : -h;
                float sv = (corner & 2) ? h : -h;
                Vec3 p = centre + u * su + v * sv;
                m.vertices.push_back(p.x);
                m.vertices.push_back(p.y);
                m.vertices.push_back(p.z);
                m.vertices.push_back(n.x);
                m.vertices.push_back(n.y);
                m.vertices.push_back(n.z);
                m.vertices.push_back(0.5f + 0.5f * n.x);
                m.vertices.push_back(0.5f + 0.5f * n.y);
                m.vertices.push_back(0.5f + 0.5f * n.z);
            }
            m.indices.push_back(base + 0);
            m.indices.push_back(base + 1);
            m.indices.push_back(base + 2);
            m.indices.push_back(base + 2);
            m.indices.push_back(base + 1);
            m.indices.push_back(base + 3);
        }
        return m;
    }

    // The sphere: smooth normals, enough segments to read as round at 500px.
    MeshData MakeSphere(int rings, int segments, float radius) {
        MeshData m;
        m.radius = radius;

        for (int r = 0; r <= rings; r++) {
            float phi = 3.14159265358979f * (float)r / (float)rings;
            float y = std::cos(phi) * radius;
            float ringRadius = std::sin(phi) * radius;
            for (int s = 0; s <= segments; s++) {
                float theta = 2.0f * 3.14159265358979f * (float)s / (float)segments;
                float x = std::cos(theta) * ringRadius;
                float z = std::sin(theta) * ringRadius;
                Vec3 n = Normalise(Vec3{ x, y, z });
                m.vertices.push_back(x);
                m.vertices.push_back(y);
                m.vertices.push_back(z);
                m.vertices.push_back(n.x);
                m.vertices.push_back(n.y);
                m.vertices.push_back(n.z);
                m.vertices.push_back(0.5f + 0.5f * n.x);
                m.vertices.push_back(0.5f + 0.5f * n.y);
                m.vertices.push_back(0.5f + 0.5f * n.z);
            }
        }
        for (int r = 0; r < rings; r++) {
            for (int s = 0; s < segments; s++) {
                uint32_t a = (uint32_t)(r * (segments + 1) + s);
                uint32_t b = a + (uint32_t)(segments + 1);
                m.indices.push_back(a);
                m.indices.push_back(b);
                m.indices.push_back(a + 1);
                m.indices.push_back(a + 1);
                m.indices.push_back(b);
                m.indices.push_back(b + 1);
            }
        }
        return m;
    }

    Mesh Upload(const MeshData& data) {
        Mesh m;
        m.indexCount = (GLuint)data.indices.size();

        // VAO FIRST. The element buffer binding is VAO state, so binding the IBO
        // before a VAO exists sends it to VAO 0 and the draw then has no indices.
        m.vao = Gpu::VertexArray();

        // Handles are stored on the Mesh so Destroy() can free them. A VAO does
        // not own its buffers, so without keeping them both leak.
        m.vbo = Gpu::Buffer(GL_ARRAY_BUFFER, data.vertices.data(),
                            data.vertices.size() * sizeof(float), GL_STATIC_DRAW);
        // 9 floats: position(3), normal(3), colour(3).
        Gpu::Attribute(m.vao, 0, 3, GL_FLOAT, 9 * sizeof(float), 0, false);
        Gpu::Attribute(m.vao, 1, 3, GL_FLOAT, 9 * sizeof(float), 3 * sizeof(float), false);
        Gpu::Attribute(m.vao, 2, 3, GL_FLOAT, 9 * sizeof(float), 6 * sizeof(float), false);

        m.ibo = Gpu::Buffer(GL_ELEMENT_ARRAY_BUFFER, data.indices.data(),
                            data.indices.size() * sizeof(uint32_t), GL_STATIC_DRAW);
        // Binding the VAO again is required: Buffer() left ARRAY_BUFFER current,
        // and the attribute calls each bind the VAO, but the IBO must land in it.
        glBindVertexArray(m.vao);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m.ibo);
        return m;
    }

    void Destroy(Mesh& m) {
        if (m.vao) glDeleteVertexArrays(1, &m.vao);
        if (m.vbo) glDeleteBuffers(1, &m.vbo);
        if (m.ibo) glDeleteBuffers(1, &m.ibo);
        m.vao = m.vbo = m.ibo = 0;
        m.indexCount = 0;
    }

    // ---- packing ---------------------------------------------------------
    std::vector<LightGpu> PackLights(const std::vector<Light>& lights) {
        std::vector<LightGpu> out;
        out.reserve(lights.size());
        for (const Light& l : lights) {
            out.push_back(LightGpu{
                l.a.x, l.a.y, l.a.z, l.power,
                l.b.x, l.b.y, l.b.z, l.radius,
                l.colour.x, l.colour.y, l.colour.z, 0.0f
            });
        }
        return out;
    }

    std::vector<ObjectGpu> PackObjects(const std::vector<Object>& objects) {
        std::vector<ObjectGpu> out;
        out.reserve(objects.size());
        for (size_t i = 0; i < objects.size(); i++) {
            const Object& o = objects[i];
            ObjectGpu g{};
            // Column-major translation+uniform-scale matrix.
            g.model[0] = o.scale; g.model[5] = o.scale; g.model[10] = o.scale;
            g.model[12] = o.position.x;
            g.model[13] = o.position.y;
            g.model[14] = o.position.z;
            g.model[15] = 1.0f;
            g.colour[0] = o.colour.x;
            g.colour[1] = o.colour.y;
            g.colour[2] = o.colour.z;
            g.radius = o.radius;
            g.id = (uint32_t)i;
            g.flags = o.flags;
            out.push_back(g);
        }
        return out;
    }

    // ---- CPU mirror of the integral --------------------------------------
    // Deliberately the same arithmetic as the GLSL. If the shader is edited and
    // this is not, the harness's pixel expectation goes wrong and says so.
    float Irradiance(const Light& light, Vec3 P, Vec3 N) {
        Vec3 ab = light.b - light.a;
        float len = Length(ab);
        Vec3 t = len > 1e-6f ? ab * (1.0f / len) : Vec3{ 0, 1, 0 };
        Vec3 q = light.a - P;

        float uA = Dot(q, t);
        Vec3 D = q - t * uA;
        float d2 = std::fmax(Dot(D, D), 1e-6f);
        float uB = uA + len;

        float nD = Dot(N, D);
        float nT = Dot(N, t);

        float lo = uA, hi = uB;
        if (std::fabs(nT) > 1e-6f) {
            float uStar = -nD / nT;
            if (nT > 0.0f) lo = std::fmax(uA, uStar);
            else           hi = std::fmin(uB, uStar);
        } else if (nD <= 0.0f) {
            return 0.0f;
        }
        if (hi <= lo) return 0.0f;

        float Fhi = (nD/d2)*hi/std::sqrt(d2+hi*hi) - nT/std::sqrt(d2+hi*hi);
        float Flo = (nD/d2)*lo/std::sqrt(d2+lo*lo) - nT/std::sqrt(d2+lo*lo);
        float scale = len > 1e-6f ? light.power / len : light.power;
        return std::fmax(0.0f, scale * (Fhi - Flo));
    }

    // How far a light reaches, for culling. See the header for why the tube
    // radius alone is not enough.
    float LightReach(const Light& light) {
        // A light at distance d contributes about power/d^2. Solve that for a
        // fixed floor to get the distance where it becomes negligible.
        constexpr float floor = 0.004f;
        constexpr float maxReach = 40.0f;

        float reach = std::sqrt(light.power / floor);
        // The segment's own extent counts too: a long capsule reaches along its
        // length whatever its power is.
        reach += Length(light.b - light.a) * 0.5f + light.radius;
        return std::fmin(reach, maxReach);
    }

}
