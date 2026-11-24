#pragma once

#include "../Resources/MeshData.hpp"

#include "../Math/math.h"

// ===========================================================================
// Engine/Core/MeshGeneration/meshgen.hpp - build geometry in code
// ===========================================================================
//
// WHY THIS EXISTS
// ---------------
// Loading a .obj gives you geometry that already exists on disk. But a lot of
// geometry should not be a file at all: a debug floor, a gizmo box, a sphere
// used to test lighting, a capsule for a character collider. Saving a cube to
// disk and loading it back is silly - it is eight corners and twelve triangles,
// and it can be computed in a few lines.
//
// This is the counterpart to the .obj loader. Both produce the SAME thing - a
// MeshData - so nothing downstream cares which one made it. A Mesh can load a
// file or take generated geometry with no change to how it draws.
//
// WHY IT PRODUCES MeshData AND NOT A MESH NODE
// --------------------------------------------
// Same reasoning as the .obj loader: MeshData is DATA. It has no GPU buffer, no
// pipeline, no transform. That means every function here is testable with no
// window and no device - you can call makeSphere() and inspect the vertices in
// a plain test program.
//
// THE VERTEX FORMAT IS THE SAME ONE THE RENDERER USES
// ---------------------------------------------------
//     Vec3 position   12 bytes
//     Vec3 normal     12 bytes
//     Vec2 uv          8 bytes
//     32 bytes total
//
// Every generator here fills NORMALS, because the lighting path needs them and a
// mesh with zeroed normals renders as a flat silhouette. UVs are filled where
// they are meaningful (a plane, a cylinder, a sphere); for a cube they are
// per-face, which is why a cube has 24 vertices rather than 8 - see makeCube.

namespace Prime::MeshGen {

    // ---- PLANE ----
    //
    // A flat quad in the XZ plane, facing +Y. `segments` subdivides it in both
    // directions: 1 gives two triangles, N gives 2*N*N.
    //
    // WHY THE PLANE IS THE USEFUL DEFAULT: it is the simplest shape with a
    // normal that matters. A floor is what most lighting tests need, and a
    // subdivided plane shows falloff smoothly instead of as one flat quad.
    MeshData makePlane(float width, float depth, int segments = 1);

    // ---- CUBE ----
    //
    // A box of the given edge length, centred at the origin.
    //
    // WHY 24 VERTICES AND NOT 8: a cube has 8 corners, but each corner is shared
    // by three faces that point in DIFFERENT directions. One vertex has one
    // normal, so the corner must be duplicated once per face. 6 faces x 4
    // vertices = 24. This is the same reason a cube drawn with 8 vertices looks
    // wrong when lit: the normals get averaged and the edges round off.
    //
    // UVs are per-face 0..1, so a texture tiles once on each face.
    MeshData makeCube(float size = 1.0f);

    // ---- SPHERE ----
    //
    // A UV sphere: `rings` horizontal bands, `segments` around each ring.
    //
    // WHY A UV SPHERE AND NOT AN ICOSPHERE: a UV sphere is much simpler to write
    // and its UVs fall out naturally (longitude/latitude), which matters as soon
    // as anything is textured. Its drawback is dense poles - triangles get
    // thinner near the top and bottom. That is a fair trade for a first version;
    // an icosphere is the upgrade when even triangle distribution matters.
    //
    // Normals are exactly the normalised position, because a sphere centred at
    // the origin has its normal pointing straight out from the centre.
    MeshData makeSphere(float radius = 1.0f, int rings = 16, int segments = 32);

    // ---- CYLINDER ----
    //
    // An upright tube along Y with flat caps.
    //
    // WHY THE SIDE AND THE CAPS USE SEPARATE VERTICES: the side's normals point
    // outward horizontally, the caps' point straight up and down. Sharing them
    // would average the normals and round off the rim - the same trap as the
    // cube's 8 vertices.
    MeshData makeCylinder(float radius = 0.5f, float height = 1.0f, int segments = 32);

}
