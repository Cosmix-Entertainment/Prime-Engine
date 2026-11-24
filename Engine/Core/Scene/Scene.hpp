#pragma once

#include "../Exposed/Exposed.hpp"
#include "../OS/FileSystem/filesystem.hpp"

#include <string>

// ===========================================================================
// Engine/Core/Scene/Scene.hpp - save and load a node tree
// ===========================================================================
//
// WHAT THIS DOES
// --------------
// Writes a subtree of nodes to a text file, and rebuilds it from one. It works
// on ANY node, because it uses the REFLECTION table rather than knowing about
// specific classes: whatever a class registers is what gets saved.
//
// WHY REFLECTION AND NOT HAND-WRITTEN SERIALISATION
// -------------------------------------------------
// Hand-writing a save/load pair per class means two functions per class that
// must stay in sync with its fields. Add a field, forget both, and the scene
// silently loses data. Reflection means the field list is already there - the
// class declares its fields once and both directions follow.
//
// WHY THE TREE IS SAVED STRUCTURALLY, NOT FLATTENED
// -------------------------------------------------
// A node's position is not on the node: it lives in a Transform3D COMPONENT that
// is itself a child node. So the tree IS the data. Saving it structurally means
// components are saved by the same code as everything else - no special case for
// "also save the transform".
//
// THE FORMAT
// ----------
//     # Prime-Engine scene
//     node "Mesh" "Cube 1"
//       field spinSpeed 0 1 0
//       field depthAlreadyWritten 1
//       node "Transform3D" "VisualInstance3D component"
//         field position -2 0 0
//         field rotation 0 0 0
//         field scaleFactor 1 1 1
//       end
//     end
//
// Plain text, like every other format in this engine, for the same reason: you
// can read the file and see exactly what the parser sees.
//
// WHAT IS NOT SAVED, AND WHY
// --------------------------
//  - HANDLE FIELDS. A Handle is an index into the runtime table, meaningful
//    only while the process lives. Writing one to a file and reading it back
//    would name whatever happens to occupy that slot next - a silent dangling
//    reference. Skipped deliberately, not forgotten.
//
//  - MESH GEOMETRY. A Mesh holds a shared_ptr<MeshResource>, which is not a
//    reflected field. So a loaded Mesh comes back with its spin and depth flags
//    but no model. Reconnecting it needs a reflected model path on Mesh, which
//    is a small separate change - noted here rather than left to be discovered.
//
//  - THE ROOT ITSELF. saveScene() writes the root's CHILDREN. A root is the
//    container the engine owns; recreating it on load would give you two.
//
// FAILURE IS A RETURN VALUE, NOT AN EXCEPTION
// -------------------------------------------
// A missing file, an unreadable file, or a malformed line all return false/0.
// A bad scene file is a normal condition, not a crash.

namespace Prime::Scene {

    // Save the CHILDREN of `root` to a text file. Returns false when the file
    // cannot be written.
    bool saveScene(const Exposed* root, const FileSystem::Path& path);

    // Load a scene file, attaching every node under `parent`.
    //
    // Returns how many nodes were created. 0 means the file could not be read
    // or contained nothing.
    //
    // WHY `parent` AND NOT "attach to the root": the caller decides where a
    // scene lands. Loading under a window is the common case; loading under a
    // dedicated container node is the tidy one.
    int loadScene(const FileSystem::Path& path, Exposed* parent);

    // ---- STRING FORMS ----
    //
    // Split out for the same reason parseObj is: these let the format be tested
    // with a string literal and no file on disk. A serialiser that can only be
    // exercised by writing a file is a serialiser nobody will test.
    std::string serialiseScene(const Exposed* root);

    int deserialiseScene(const std::string& text, Exposed* parent);

}
