#include "BezierCurve3D.hpp"

#include "../../../OS/FileSystem/filesystem.hpp"
#include "../../../Log/Engine.hpp"

#include <cstdlib>
#include <sstream>
#include <string>
#include <vector>

// ===========================================================================
// The curve parser
// ===========================================================================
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
// WHY THE POINTS ARE LOCAL OFFSETS: the curve is part of whatever node uses it,
// so it must travel with that node. A world-space curve would have its points
// stay behind while the node moved.

namespace Prime::Resources {

    namespace {

        // Strip a comment, then split on whitespace. Stripping BEFORE splitting
        // is what makes `point 1 2 3 # corner` parse the same as without the
        // comment - stripping after would leave "#" and the words after it as
        // tokens that fail to convert to numbers.
        std::vector<std::string> tokenise(const std::string& line) {
            std::string stripped = line;

            const size_t hash = stripped.find('#');
            if (hash != std::string::npos) stripped.erase(hash);

            std::vector<std::string> tokens;
            std::istringstream stream(stripped);
            std::string token;
            while (stream >> token) tokens.push_back(token);
            return tokens;
        }

        // Read `count` floats starting at tokens[index]. Returns false when
        // there are too few tokens or a token is not a number.
        bool readFloats(const std::vector<std::string>& tokens, size_t index,
                        int count, float* out) {
            if (tokens.size() < index + (size_t)count) return false;
            for (int i = 0; i < count; ++i) {
                const char* text = tokens[index + (size_t)i].c_str();
                char* end = nullptr;
                const float value = std::strtof(text, &end);
                // strtof leaves end at the start pointer when nothing converted.
                if (end == text) return false;
                out[i] = value;
            }
            return true;
        }

    } // namespace

    std::shared_ptr<BezierCurve3D> parseCurve(const std::string& text,
                                              const FileSystem::Path& sourcePath) {
        auto curve = std::make_shared<BezierCurve3D>();
        curve->sourcePath = sourcePath;

        std::istringstream stream(text);
        std::string line;

        while (std::getline(stream, line)) {
            const std::vector<std::string> tokens = tokenise(line);
            if (tokens.empty()) continue;

            const std::string& key = tokens[0];
            float values[3] = { 0.0f, 0.0f, 0.0f };

            if (key == "point") {
                if (readFloats(tokens, 1, 3, values)) {
                    curve->points.push_back(Vec3(values[0], values[1], values[2]));
                }
            }
            else if (key == "subdivisions") {
                if (readFloats(tokens, 1, 1, values)) {
                    // Clamped: a stray large value would blow past the segment
                    // budget the renderer can hold.
                    int n = (int)values[0];
                    if (n < 1) n = 1;
                    if (n > 64) n = 64;
                    curve->subdivisions = n;
                }
            }
            else {
                // UNKNOWN KEY: SKIP, DO NOT FAIL. A file written for a future
                // version must still load here; failing would make every format
                // addition a breaking change.
            }
        }

        // A curve needs at least two points to be anything at all. One point is
        // not a curve, and returning it would give a node a "curve" that
        // flattens to nothing - which looks like a rendering bug rather than a
        // bad asset.
        if (curve->points.size() < 2) {
            Prime::log("CurveLoader", sourcePath.str().c_str(),
                "Needs At Least 2 Points (got %zu) - Not Loaded",
                curve->points.size());
            return nullptr;
        }

        return curve;
    }

    std::shared_ptr<BezierCurve3D> loadCurve(const FileSystem::Path& path) {
        const std::string text = FileSystem::readTextFile(path);

        if (text.empty()) {
            Prime::log("CurveLoader", path.str().c_str(),
                "File Empty Or Unreadable");
            return nullptr;
        }

        return parseCurve(text, path);
    }

}
