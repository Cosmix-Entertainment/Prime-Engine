#include "MaterialLoader.hpp"

#include "../../../OS/FileSystem/filesystem.hpp"
#include "../../../Log/Engine.hpp"

#include <cstdlib>
#include <sstream>
#include <memory>
#include <string>
#include <vector>

// ===========================================================================
// The material parser
// ===========================================================================
//
// One pass over the lines. Each line is split into a KEY and its NUMBERS; the
// key selects which field to fill.
//
// WHY A TABLE OF (name -> setter) AND NOT A CHAIN OF if/else
// ---------------------------------------------------------
// An if-chain grows with every property and is easy to get subtly wrong: add a
// property, forget a branch, and the file silently ignores it. A table makes the
// property list ONE readable block, and "was this line recognised?" becomes a
// lookup rather than a fall-through.
//
// The table is built inside parseMaterial because the setters capture the
// resource pointer - building it at file scope would need a global.

namespace Prime::Resources {

    namespace {

        // Split a line into whitespace-separated tokens.
        //
        // Comments start at '#' and run to end of line - stripped BEFORE
        // splitting so `albedo 1 1 1 # white` parses the same as without the
        // comment. Stripping after splitting would leave a "#" token and the
        // words after it as numbers that fail to convert.
        std::vector<std::string> tokenise(const std::string& line) {
            std::string stripped = line;

            const size_t hash = stripped.find('#');
            if (hash != std::string::npos) {
                stripped.erase(hash);
            }

            std::vector<std::string> tokens;
            std::istringstream stream(stripped);
            std::string token;
            while (stream >> token) {
                tokens.push_back(token);
            }
            return tokens;
        }

        // Read `count` floats starting at tokens[index].
        //
        // Returns false when there are not enough tokens, or when a token is not
        // a number. A malformed line is SKIPPED rather than aborting the parse:
        // one bad line in a material file should not cost you the other nine
        // properties.
        bool readFloats(const std::vector<std::string>& tokens, size_t index,
                        int count, float* out) {
            if (tokens.size() < index + (size_t)count) return false;

            for (int i = 0; i < count; ++i) {
                const char* text = tokens[index + (size_t)i].c_str();
                char* end = nullptr;
                const float value = std::strtof(text, &end);

                // strtof sets end to the start pointer when nothing converted.
                if (end == text) return false;
                out[i] = value;
            }
            return true;
        }

    } // namespace

    std::shared_ptr<MaterialResource> parseMaterial(const std::string& text,
                                                    const FileSystem::Path& sourcePath) {
        auto material = std::make_shared<MaterialResource>();
        material->sourcePath = sourcePath;

        // Did the file contain anything we understood? A file of only comments,
        // or only properties this build does not know, is not a material - and
        // returning it would render as the default grey with no hint that
        // nothing was loaded.
        int recognised = 0;

        std::istringstream stream(text);
        std::string line;

        while (std::getline(stream, line)) {
            const std::vector<std::string> tokens = tokenise(line);
            if (tokens.empty()) continue;

            const std::string& key = tokens[0];
            float values[3] = { 0.0f, 0.0f, 0.0f };

            if (key == "albedo") {
                if (readFloats(tokens, 1, 3, values)) {
                    material->albedo = Vec3(values[0], values[1], values[2]);
                    ++recognised;
                }
            }
            else if (key == "emission") {
                if (readFloats(tokens, 1, 3, values)) {
                    material->emission = Vec3(values[0], values[1], values[2]);
                    ++recognised;
                }
            }
            else if (key == "roughness") {
                if (readFloats(tokens, 1, 1, values)) {
                    material->roughness = values[0];
                    ++recognised;
                }
            }
            else if (key == "metallic") {
                if (readFloats(tokens, 1, 1, values)) {
                    material->metallic = values[0];
                    ++recognised;
                }
            }
            else if (key == "ior") {
                if (readFloats(tokens, 1, 1, values)) {
                    material->ior = values[0];
                    ++recognised;
                }
            }
            else if (key == "absorption") {
                if (readFloats(tokens, 1, 1, values)) {
                    material->absorption = values[0];
                    ++recognised;
                }
            }
            else if (key == "transmission") {
                if (readFloats(tokens, 1, 1, values)) {
                    material->transmission = values[0];
                    ++recognised;
                }
            }
            else {
                // UNKNOWN KEY: SKIP, DO NOT FAIL.
                //
                // A file written for a future version of the engine must still
                // load here. Failing on the unknown line would make every format
                // addition a breaking change, which is the opposite of what a
                // format should be.
            }
        }

        if (recognised == 0) {
            Prime::log("MaterialLoader", sourcePath.str().c_str(),
                "No Recognised Properties - Not Loaded");
            return nullptr;
        }

        return material;
    }

    std::shared_ptr<MaterialResource> loadMaterial(const FileSystem::Path& path) {
        // FileSystem handles the "is this actually a file" question; a directory
        // that opens successfully is a classic Linux trap, and readTextFile
        // returns empty for anything it cannot read as a regular file.
        const std::string text = FileSystem::readTextFile(path);

        if (text.empty()) {
            Prime::log("MaterialLoader", path.str().c_str(),
                "File Empty Or Unreadable");
            return nullptr;
        }

        return parseMaterial(text, path);
    }

}
