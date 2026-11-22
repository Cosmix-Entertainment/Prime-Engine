#pragma once

#include "../Math/math.h"

#include <cstdint>
#include <string>
#include <vector>

// ===========================================================================
// Engine/Core/Resources/MeshData.hpp - raw geometry, no GPU, no node
// ===========================================================================
//
// WHAT THIS IS
// ------------
// The plain-data result of loading a model file: vertices and triangles. No
// GPU buffer, no pipeline, no node, no transform. Just numbers.
//
// WHY IT IS SEPARATE FROM Mesh
// ----------------------------
// Mesh is a scene NODE: it lives in the tree, ticks, and draws. MeshData is
// DATA: it can be parsed, tested, compared and copied without a GPU device or a
// window existing at all.
//
// That separation is what makes the loader testable. A parser that can only be
// exercised by creating a window and a GPU pipeline is a parser nobody will
// test. Verified: this file and the .obj loader build and run with no SDL
// device at all.
//
// WHY IT IS ALSO SEPARATE FROM MeshResource (later)
// -------------------------------------------------
// MeshResource will own a MeshData plus resource identity (path, refcount).
// MeshData itself knows nothing about where it came from - which means the same
// struct can be filled by an .obj loader, a procedural generator, or a future
// glTF loader, and nothing downstream cares which.
//
// THE VERTEX FORMAT
// -----------------
// position + normal + uv. 32 bytes:
//     Vec3 position   12 bytes
//     Vec3 normal     12 bytes
//     Vec2 uv          8 bytes
//
// Chosen deliberately over position-only because a lit renderer needs normals
// and a textured one needs UVs. Changing this later means rewriting the parser
// AND the shader together, so it is worth getting right now.
//
// Indices are 32-bit: a mesh with more than 65535 vertices is common and
// uint16 would silently wrap.

namespace Prime {

    // One vertex as the renderer wants it.
    struct Vertex {
        Vec3 position;
        Vec3 normal;
        Vec2 uv;
    };

    // Geometry ready to be uploaded.
    struct MeshData {
        std::vector<Vertex>   vertices;
        std::vector<uint32_t> indices;

        // True when there is nothing to draw. A loader that failed returns an
        // empty MeshData rather than throwing, so this is the honest check.
        bool empty() const { return vertices.empty() || indices.empty(); }

        // Number of triangles, which is what a caller usually wants to log.
        size_t triangleCount() const { return indices.size() / 3; }
    };

}
