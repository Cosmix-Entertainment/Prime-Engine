#pragma once

#include "../../Resources/MaterialResource/MaterialResource.hpp"
#include "../../../OS/FileSystem/filesystem.hpp"

#include <memory>
#include <string>

// ===========================================================================
// Engine/Core/Resources/Loaders/MaterialLoader/MaterialLoader.hpp
// ===========================================================================
//
// THE FORMAT
// ----------
// A material file is plain text, one property per line:
//
//     # a comment
//     albedo      0.85 0.85 0.90
//     roughness   0.5
//     metallic    0.0
//     ior         1.5
//     absorption  0.02
//     transmission 0.0
//     emission    0.0 0.0 0.0
//
// WHY PLAIN TEXT, THE SAME REASON AS .obj: you can open the file in any editor
// and see exactly the bytes the parser sees. For a format you want to read and
// trust, that matters more than compactness. A material is a dozen numbers - the
// size difference against binary is nothing.
//
// WHY ONE PROPERTY PER LINE AND NOT A KEY=VALUE BLOCK: a line-based format
// tolerates unknown properties gracefully (skip the line, keep going), which
// means an OLD loader reading a NEW file degrades instead of failing. That
// matters as soon as more properties are added.
//
// UNKNOWN LINES ARE SKIPPED, NOT ERRORS. A material file written for a future
// version of the engine must still load in this one - the properties it does not
// understand are simply ignored, and the ones it does understand are used. The
// alternative (rejecting the whole file) makes every format addition a breaking
// change.
//
// FAILURE IS A RETURN VALUE, NOT AN EXCEPTION
// -------------------------------------------
// A missing or unreadable file returns nullptr. A file with no recognisable
// properties returns nullptr too - an empty material would silently render as
// the default grey, which hides the fact that nothing was loaded.

namespace Prime::Resources {

    // Load a material from a file. Returns nullptr when the file cannot be read
    // or contained nothing usable.
    std::shared_ptr<MaterialResource> loadMaterial(const FileSystem::Path& path);

    // Parse material text already in memory.
    //
    // Split out for the same reason parseObj is: it lets the parser be tested
    // with a string literal and no file on disk.
    std::shared_ptr<MaterialResource> parseMaterial(const std::string& text,
                                                    const FileSystem::Path& sourcePath);

}
