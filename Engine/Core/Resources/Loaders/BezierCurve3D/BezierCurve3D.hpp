#pragma once

#include "../../Resources/BezierCurve3D/BezierCurve3D.hpp"
#include "../../../OS/FileSystem/filesystem.hpp"

#include <memory>
#include <string>

// ===========================================================================
// Engine/Core/Resources/Loaders/BezierCurve3D/BezierCurve3D.hpp
// ===========================================================================
//
// NOTE THE NAME COLLISION, WHICH IS DELIBERATE:
//
//     Resources/BezierCurve3D/BezierCurve3D.hpp   the RESOURCE (data)
//     Loaders/BezierCurve3D/BezierCurve3D.hpp     the LOADER  (parse)
//
// Each directory holds a file named after what it deals with, so the path says
// what you are looking at. A loader never mixes with its resource.
//
// THE FORMAT
// ----------
//     # a comment
//     point        0.0 0.0 0.0
//     point        4.0 5.0 0.0
//     point        8.0 0.0 0.0
//     subdivisions 8
//
// WHY "point" REPEATED AND NOT ONE LINE OF NUMBERS: a curve's degree is how many
// points it has, and that has no natural limit. One line per point means the
// count is implicit in the file - no header number to keep in sync with the
// actual data, which is the kind of duplication that drifts.
//
// UNKNOWN LINES ARE SKIPPED, NOT ERRORS - the same rule the material loader
// follows: a file written for a future version of the engine must still load in
// this one.
//
// FAILURE IS A RETURN VALUE, NOT AN EXCEPTION
// -------------------------------------------
// A missing or unreadable file returns nullptr, and so does a file with fewer
// than two points - a "curve" of one point flattens to nothing, which would look
// like a rendering bug rather than a bad asset.

namespace Prime::Resources {

    // Load a curve from a file. Returns nullptr when it cannot be read or has
    // fewer than two points.
    std::shared_ptr<BezierCurve3D> loadCurve(const FileSystem::Path& path);

    // Parse curve text already in memory.
    //
    // Split out for the same reason parseObj is: it lets the parser be tested
    // with a string literal and no file on disk.
    std::shared_ptr<BezierCurve3D> parseCurve(const std::string& text,
                                              const FileSystem::Path& sourcePath);

}
