#pragma once

#include "../MeshData.hpp"
#include "../../OS/FileSystem/filesystem.hpp"

// ===========================================================================
// Engine/Core/Resources/Loaders/ObjLoader.hpp - parse a Wavefront .obj file
// ===========================================================================
//
// WHY .OBJ FIRST
// --------------
// It is a plain-text format. You can open one in any editor and see exactly the
// bytes the parser sees - which matters enormously for a parser you want to
// read line by line and trust. Compare glTF (JSON + binary buffers + base64
// data URIs) or FBX (proprietary binary): both are unreadable without tooling.
//
// The whole format, for our purposes, is four line types:
//
//     v  x y z            a vertex position
//     vn x y z            a vertex normal
//     vt u v              a texture coordinate
//     f  a/b/c d/e/f g/h/i   a triangle (or polygon) of vertex references
//
// Everything else (o, g, s, usemtl, mtllib, comments) is ignored.
//
// THE FOUR EDGE CASES THAT MAKE .OBJ PARSING TRICKY
// -------------------------------------------------
// A naive parser handles the happy path and then quietly produces garbage:
//
//  1. NEGATIVE INDICES. `f -1 -2 -3` means "count backwards from the end of the
//     vertex list as it stands right now". A file using them cannot be parsed
//     by simple subtraction after the whole file is read, because the meaning
//     depends on how many vertices had been declared at that line. Handled by
//     resolving them against the current count at parse time.
//
//  2. MISSING COMPONENTS. The three index parts are optional:
//         f 1 2 3          position only
//         f 1/1 2/2 3/3    position + texcoord
//         f 1//1 2//2 3//3 position + normal (empty middle field)
//         f 1/1/1 2/2/2 3/3/3  all three
//     Splitting on '/' naively gives an empty string for the missing part,
//     which stoi throws on. Handled by checking for an empty field.
//
//  3. POLYGONS, NOT JUST TRIANGLES. `f 1 2 3 4` is a quad. The renderer only
//     draws triangles, so any face with more than three vertices is FAN
//     TRIANGULATED: (v0,v1,v2), (v0,v2,v3), (v0,v3,v4)... This is correct for
//     convex polygons, which is what .obj faces are required to be.
//
//  4. MISSING NORMALS. Many .obj files have no `vn` lines at all. Rather than
//     leaving normals at zero (which makes everything black under lighting),
//     a missing normal is COMPUTED by averaging the face normals that touch
//     each vertex. That is what every loader does, and doing it here means the
//     renderer never has to special-case it.
//
// FAILURE IS A RETURN VALUE, NOT AN EXCEPTION
// -------------------------------------------
// A missing file, an unreadable file, or a file with no usable faces all return
// an EMPTY MeshData. Callers check empty(). Nothing throws - a bad asset is a
// normal condition in an engine, not a crash.

namespace Prime::Resources {

    // Parse an .obj file into geometry.
    //
    // Returns an empty MeshData when the file cannot be read or contains no
    // triangles. Never throws.
    MeshData loadObj(const FileSystem::Path& path);

    // Parse .obj text that is already in memory.
    //
    // Split out from loadObj so the parser can be tested with a string literal,
    // with no file on disk. That is the difference between a parser you can
    // unit-test and one you can only exercise by shipping an asset.
    MeshData parseObj(const std::string& text);

}
