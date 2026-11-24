#include "meshgen.hpp"

#include <cmath>

// ===========================================================================
// Engine/Core/MeshGeneration/meshgen.cpp
// ===========================================================================
//
// Every generator here is plain arithmetic: fill vertices, fill indices, return.
// No GPU, no device, no window - so all of it is testable in a program that only
// links math and std.
//
// THE ONE RULE THAT MATTERS ACROSS ALL OF THESE: a vertex has ONE normal, so a
// corner shared by faces pointing in different directions must be DUPLICATED.
// Getting that wrong does not fail to draw - it draws and looks subtly wrong,
// because the averaged normal rounds the edges off. That is why a cube here has
// 24 vertices rather than 8, and why a cylinder's rim is duplicated.

namespace Prime::MeshGen {

    // =======================================================================
    // PLANE
    // =======================================================================
    //
    // A quad in the XZ plane facing +Y, subdivided into an N x N grid.
    //
    // WHY SUBDIVIDE A FLAT QUAD AT ALL: lighting is computed PER FRAGMENT from
    // interpolated normals. On a single quad the interpolation is exact, so
    // subdivision changes nothing visually. It matters when the geometry is
    // deformed (a heightmap, a cloth) or when per-vertex data needs density -
    // and it costs nothing to support now.
    MeshData makePlane(float width, float depth, int segments) {
        MeshData out;
        if (segments < 1) segments = 1;

        const float halfW = width * 0.5f;
        const float halfD = depth * 0.5f;
        const float stepX = width  / (float)segments;
        const float stepZ = depth  / (float)segments;

        // Vertices: (segments+1)^2 grid points. Normal is +Y everywhere, because
        // the plane is flat - the one case where no duplication is needed.
        for (int z = 0; z <= segments; ++z) {
            for (int x = 0; x <= segments; ++x) {
                Vertex v;
                v.position = Vec3(-halfW + stepX * (float)x,
                                  0.0f,
                                  -halfD + stepZ * (float)z);
                v.normal = Vec3(0.0f, 1.0f, 0.0f);
                v.uv = Vec2((float)x / (float)segments,
                            (float)z / (float)segments);
                out.vertices.push_back(v);
            }
        }

        // Indices: two triangles per grid cell.
        //
        // WINDING ORDER MATTERS. The engine does not enable back-face culling
        // yet, so a wrongly wound triangle still draws - but the day culling is
        // turned on, every wrongly wound face vanishes. Counter-clockwise when
        // viewed from +Y is the convention here.
        const int rowStride = segments + 1;
        for (int z = 0; z < segments; ++z) {
            for (int x = 0; x < segments; ++x) {
                uint32_t a = (uint32_t)(z * rowStride + x);
                uint32_t b = a + 1;
                uint32_t c = a + (uint32_t)rowStride;
                uint32_t d = c + 1;

                out.indices.push_back(a);
                out.indices.push_back(c);
                out.indices.push_back(b);

                out.indices.push_back(b);
                out.indices.push_back(c);
                out.indices.push_back(d);
            }
        }

        return out;
    }

    // =======================================================================
    // CUBE
    // =======================================================================
    //
    // 24 vertices, 36 indices. Six faces, each with its own four corners.
    //
    // WHY NOT 8 VERTICES: a corner belongs to three faces with three DIFFERENT
    // normals. A vertex carries ONE normal, so sharing the corner would force
    // the three normals to be averaged - and a cube lit that way has soft,
    // rounded edges instead of crisp ones. 24 is not waste; it is the price of
    // correct shading.
    MeshData makeCube(float size) {
        MeshData out;
        const float h = size * 0.5f;

        // One face: four corners given in counter-clockwise order seen from
        // OUTSIDE the cube, plus the normal they all share.
        struct Face {
            Vec3 corners[4];
            Vec3 normal;
        };

        // Each face's corners are listed so that walking them in order traces
        // the face counter-clockwise from outside. The two triangles are then
        // (0,1,2) and (0,2,3), which inherits that winding.
        const Face faces[6] = {
            // +X
            {{Vec3( h,-h, h), Vec3( h,-h,-h), Vec3( h, h,-h), Vec3( h, h, h) },
             Vec3(1,0,0)},
            // -X
            {{Vec3(-h,-h,-h), Vec3(-h,-h, h), Vec3(-h, h, h), Vec3(-h, h,-h) },
             Vec3(-1,0,0)},
            // +Y
            {{Vec3(-h, h, h), Vec3( h, h, h), Vec3( h, h,-h), Vec3(-h, h,-h) },
             Vec3(0,1,0)},
            // -Y
            {{Vec3(-h,-h,-h), Vec3( h,-h,-h), Vec3( h,-h, h), Vec3(-h,-h, h) },
             Vec3(0,-1,0)},
            // +Z
            {{Vec3(-h,-h, h), Vec3( h,-h, h), Vec3( h, h, h), Vec3(-h, h, h) },
             Vec3(0,0,1)},
            // -Z
            {{Vec3( h,-h,-h), Vec3(-h,-h,-h), Vec3(-h, h,-h), Vec3( h, h,-h) },
             Vec3(0,0,-1)},
        };

        // Per-face UVs. Every face gets the full 0..1 square, so a texture tiles
        // once on each face rather than wrapping across the whole cube.
        const Vec2 uvs[4] = { Vec2(0,0), Vec2(1,0), Vec2(1,1), Vec2(0,1) };

        for (int f = 0; f < 6; ++f) {
            const uint32_t base = (uint32_t)out.vertices.size();

            for (int c = 0; c < 4; ++c) {
                Vertex v;
                v.position = faces[f].corners[c];
                v.normal   = faces[f].normal;
                v.uv       = uvs[c];
                out.vertices.push_back(v);
            }

            // Two triangles: 0-1-2 and 0-2-3.
            out.indices.push_back(base + 0);
            out.indices.push_back(base + 1);
            out.indices.push_back(base + 2);

            out.indices.push_back(base + 0);
            out.indices.push_back(base + 2);
            out.indices.push_back(base + 3);
        }

        return out;
    }

    // =======================================================================
    // SPHERE
    // =======================================================================
    //
    // A UV sphere: `rings` bands from pole to pole, `segments` around each.
    //
    // THE POLE PROBLEM: at the top and bottom, all `segments` vertices coincide
    // in space. They are kept as separate vertices because their UVs differ
    // (longitude is undefined at a pole, so the seam is arbitrary). That is the
    // standard compromise: a few degenerate triangles at the poles, but a clean
    // UV seam.
    MeshData makeSphere(float radius, int rings, int segments) {
        MeshData out;
        if (rings < 2) rings = 2;
        if (segments < 3) segments = 3;

        const float pi = 3.14159265358979323846f;

        // rings+1 rows of vertices, from the north pole (phi = 0) to the south
        // (phi = pi). Each row has segments+1 vertices so the seam duplicates
        // the first one, giving a clean UV wrap.
        for (int r = 0; r <= rings; ++r) {
            const float phi = pi * (float)r / (float)rings;
            const float sinPhi = std::sin(phi);
            const float cosPhi = std::cos(phi);

            for (int s = 0; s <= segments; ++s) {
                const float theta = 2.0f * pi * (float)s / (float)segments;
                const float sinTheta = std::sin(theta);
                const float cosTheta = std::cos(theta);

                // Unit direction, then scaled by radius.
                const Vec3 dir(sinPhi * cosTheta, cosPhi, sinPhi * sinTheta);

                Vertex v;
                v.position = dir * radius;
                // FOR A SPHERE CENTRED AT THE ORIGIN the normal IS the direction.
                // No cross products, no face averaging - exact by construction.
                v.normal = dir;
                v.uv = Vec2((float)s / (float)segments,
                            1.0f - (float)r / (float)rings);
                out.vertices.push_back(v);
            }
        }

        // Two triangles per quad between adjacent rows. The top and bottom rows
        // produce degenerate triangles (a zero-area one), which is harmless -
        // they rasterise to nothing.
        const int rowStride = segments + 1;
        for (int r = 0; r < rings; ++r) {
            for (int s = 0; s < segments; ++s) {
                const uint32_t a = (uint32_t)(r * rowStride + s);
                const uint32_t b = a + 1;
                const uint32_t c = a + (uint32_t)rowStride;
                const uint32_t d = c + 1;

                out.indices.push_back(a);
                out.indices.push_back(c);
                out.indices.push_back(b);

                out.indices.push_back(b);
                out.indices.push_back(c);
                out.indices.push_back(d);
            }
        }

        return out;
    }

    // =======================================================================
    // CYLINDER
    // =======================================================================
    //
    // A tube along Y with flat caps.
    //
    // WHY THE RIM IS DUPLICATED: the side's normal points outward horizontally,
    // the cap's points straight up. A vertex at the rim can only hold one, so
    // the rim appears twice - once for the side, once for the cap. Sharing it
    // would average the two normals and produce a rounded lip instead of a
    // crisp edge.
    MeshData makeCylinder(float radius, float height, int segments) {
        MeshData out;
        if (segments < 3) segments = 3;

        const float pi = 3.14159265358979323846f;
        const float halfH = height * 0.5f;

        // ---- THE SIDE ----
        //
        // Two rings (top and bottom), each duplicated around the seam so the UV
        // wraps cleanly - same reasoning as the sphere.
        const uint32_t sideBase = (uint32_t)out.vertices.size();
        for (int s = 0; s <= segments; ++s) {
            const float theta = 2.0f * pi * (float)s / (float)segments;
            const float cosT = std::cos(theta);
            const float sinT = std::sin(theta);

            const Vec3 normal(cosT, 0.0f, sinT);
            const float u = (float)s / (float)segments;

            // Bottom rim vertex.
            Vertex vb;
            vb.position = Vec3(cosT * radius, -halfH, sinT * radius);
            vb.normal   = normal;
            vb.uv       = Vec2(u, 1.0f);
            out.vertices.push_back(vb);

            // Top rim vertex.
            Vertex vt;
            vt.position = Vec3(cosT * radius, halfH, sinT * radius);
            vt.normal   = normal;
            vt.uv       = Vec2(u, 0.0f);
            out.vertices.push_back(vt);
        }

        // The side's triangles: each segment is a quad between the two rings.
        // Vertex layout is [bottom0, top0, bottom1, top1, ...].
        for (int s = 0; s < segments; ++s) {
            const uint32_t b0 = sideBase + (uint32_t)(s * 2);
            const uint32_t t0 = b0 + 1;
            const uint32_t b1 = b0 + 2;
            const uint32_t t1 = b0 + 3;

            out.indices.push_back(b0);
            out.indices.push_back(t0);
            out.indices.push_back(b1);

            out.indices.push_back(b1);
            out.indices.push_back(t0);
            out.indices.push_back(t1);
        }

        // ---- THE CAPS ----
        //
        // A fan around a centre vertex. The centre gets its own vertex so its
        // normal can point straight along Y, and the rim is duplicated with that
        // same normal.
        //
        // TOP CAP (normal +Y).
        {
            const uint32_t centre = (uint32_t)out.vertices.size();
            Vertex vc;
            vc.position = Vec3(0.0f, halfH, 0.0f);
            vc.normal   = Vec3(0.0f, 1.0f, 0.0f);
            vc.uv       = Vec2(0.5f, 0.5f);
            out.vertices.push_back(vc);

            const uint32_t rimStart = (uint32_t)out.vertices.size();
            for (int s = 0; s <= segments; ++s) {
                const float theta = 2.0f * pi * (float)s / (float)segments;
                const float cosT = std::cos(theta);
                const float sinT = std::sin(theta);

                Vertex v;
                v.position = Vec3(cosT * radius, halfH, sinT * radius);
                v.normal   = Vec3(0.0f, 1.0f, 0.0f);
                // Map the disc to 0..1 so a texture covers the cap.
                v.uv = Vec2(0.5f + 0.5f * cosT, 0.5f + 0.5f * sinT);
                out.vertices.push_back(v);
            }

            for (int s = 0; s < segments; ++s) {
                out.indices.push_back(centre);
                out.indices.push_back(rimStart + (uint32_t)s);
                out.indices.push_back(rimStart + (uint32_t)s + 1);
            }
        }

        // BOTTOM CAP (normal -Y). Wound the other way, so it faces DOWN.
        {
            const uint32_t centre = (uint32_t)out.vertices.size();
            Vertex vc;
            vc.position = Vec3(0.0f, -halfH, 0.0f);
            vc.normal   = Vec3(0.0f, -1.0f, 0.0f);
            vc.uv       = Vec2(0.5f, 0.5f);
            out.vertices.push_back(vc);

            const uint32_t rimStart = (uint32_t)out.vertices.size();
            for (int s = 0; s <= segments; ++s) {
                const float theta = 2.0f * pi * (float)s / (float)segments;
                const float cosT = std::cos(theta);
                const float sinT = std::sin(theta);

                Vertex v;
                v.position = Vec3(cosT * radius, -halfH, sinT * radius);
                v.normal   = Vec3(0.0f, -1.0f, 0.0f);
                v.uv = Vec2(0.5f + 0.5f * cosT, 0.5f + 0.5f * sinT);
                out.vertices.push_back(v);
            }

            // REVERSED winding: the fan runs the other way so the face points
            // down. Using the same order as the top cap would make the bottom
            // invisible the moment back-face culling is enabled.
            for (int s = 0; s < segments; ++s) {
                out.indices.push_back(centre);
                out.indices.push_back(rimStart + (uint32_t)s + 1);
                out.indices.push_back(rimStart + (uint32_t)s);
            }
        }

        return out;
    }

}
