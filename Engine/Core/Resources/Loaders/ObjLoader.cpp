#include "ObjLoader.hpp"

#include <cmath>
#include <cstdint>
#include <sstream>
#include <string>
#include <vector>

// The .obj parser.
//
// Structure: three passes over the file's lines.
//   PASS 1  collect raw v / vn / vt values into flat lists
//   PASS 2  resolve each `f` line into triangles, recording which raw entries
//           each corner uses
//   PASS 3  build the final Vertex list (position + normal + uv per corner)
//
// WHY THREE PASSES RATHER THAN ONE: pass 2 needs to know how many vertices exist
// at each line for negative indices, and pass 3 needs all the face normals
// before it can average them for vertices that had no `vn`. Doing it in one pass
// would mean holding half-built state and patching it later.

namespace Prime::Resources {

    namespace {

        // Split a face token like "3/7/2" or "3//2" into its three parts.
        //
        // Returns false when the token is malformed. An empty part is legal and
        // means "this face has no texcoord/normal for this corner" - which is
        // why each field is a string plus a "present" flag rather than an int.
        struct FaceRef {
            int position = 0;   // 1-based in the file; resolved to 0-based later
            int texcoord = 0;
            int normal   = 0;
            bool hasTexcoord = false;
            bool hasNormal   = false;
        };

        bool parseFaceRef(const std::string& token, FaceRef& out) {
            out = FaceRef{};

            // Split on '/', keeping empty fields: "3//2" must give ["3","","2"].
            std::vector<std::string> parts;
            std::string current;
            for (char c : token) {
                if (c == '/') { parts.push_back(current); current.clear(); }
                else current += c;
            }
            parts.push_back(current);

            if (parts.empty() || parts[0].empty()) return false;

            try {
                out.position = std::stoi(parts[0]);
            } catch (...) {
                // stoi throws on anything that is not a number - a malformed
                // file must not unwind the stack. Returning false lets the
                // caller skip the whole face.
                return false;
            }

            if (parts.size() > 1 && !parts[1].empty()) {
                try { out.texcoord = std::stoi(parts[1]); out.hasTexcoord = true; }
                catch (...) { out.hasTexcoord = false; }
            }

            if (parts.size() > 2 && !parts[2].empty()) {
                try { out.normal = std::stoi(parts[2]); out.hasNormal = true; }
                catch (...) { out.hasNormal = false; }
            }

            return true;
        }

        // Turn a 1-based (or negative) .obj index into a 0-based index into a
        // list that currently holds `count` entries.
        //
        // NEGATIVE INDEX SEMANTICS: `-1` means "the last one declared so far",
        // so it resolves to count-1. `-2` is count-2. This is why resolution
        // must happen DURING parsing, against the count at that moment - a
        // negative index in a file with more vertices declared later would
        // resolve differently if it were done at the end.
        //
        // Returns -1 when out of range, so the caller can skip the face rather
        // than reading past the end of a vector.
        int resolveIndex(int objIndex, size_t count) {
            if (objIndex > 0) {
                int zeroBased = objIndex - 1;
                return (zeroBased >= 0 && (size_t)zeroBased < count) ? zeroBased : -1;
            }
            if (objIndex < 0) {
                int zeroBased = (int)count + objIndex;
                return (zeroBased >= 0 && (size_t)zeroBased < count) ? zeroBased : -1;
            }
            return -1;   // 0 is not a valid .obj index
        }

    }   // anonymous namespace

    MeshData parseObj(const std::string& text) {
        MeshData result;

        // Raw values, in file order. These are shared: two corners may point at
        // the same `v` line but different `vn` lines, so a corner is a
        // (position, normal, texcoord) TRIPLE, not a single index.
        std::vector<Vec3> rawPositions;
        std::vector<Vec3> rawNormals;
        std::vector<Vec2> rawTexcoords;

        // One entry per triangle corner, holding the three raw indices.
        struct Corner { int p = -1; int n = -1; int t = -1; };
        std::vector<Corner> corners;

        std::istringstream stream(text);
        std::string line;

        while (std::getline(stream, line)) {
            // Strip a trailing \r so files saved on Windows parse the same.
            if (!line.empty() && line.back() == '\r') line.pop_back();

            // Comments and blank lines.
            if (line.empty() || line[0] == '#') continue;

            std::istringstream fields(line);
            std::string keyword;
            fields >> keyword;

            if (keyword == "v") {
                float x = 0, y = 0, z = 0;
                if (fields >> x >> y >> z) rawPositions.push_back(Vec3(x, y, z));
            } else if (keyword == "vn") {
                float x = 0, y = 0, z = 0;
                if (fields >> x >> y >> z) rawNormals.push_back(Vec3(x, y, z));
            } else if (keyword == "vt") {
                float u = 0, v = 0;
                // A `vt` line may have a third (w) component; ignore it.
                if (fields >> u >> v) rawTexcoords.push_back(Vec2(u, v));
            } else if (keyword == "f") {
                // Collect this face's corners.
                std::vector<FaceRef> refs;
                std::string token;
                while (fields >> token) {
                    FaceRef ref;
                    if (!parseFaceRef(token, ref)) { refs.clear(); break; }
                    refs.push_back(ref);
                }

                // A face needs at least three corners to make a triangle.
                if (refs.size() < 3) continue;

                // Resolve each corner's indices against the counts AT THIS LINE.
                std::vector<Corner> resolved;
                resolved.reserve(refs.size());
                bool ok = true;
                for (const FaceRef& ref : refs) {
                    Corner c;
                    c.p = resolveIndex(ref.position, rawPositions.size());
                    if (c.p < 0) { ok = false; break; }

                    // A missing or out-of-range normal is left as -1, which
                    // pass 3 fills in by averaging.
                    c.n = ref.hasNormal ? resolveIndex(ref.normal, rawNormals.size()) : -1;
                    c.t = ref.hasTexcoord ? resolveIndex(ref.texcoord, rawTexcoords.size()) : -1;

                    resolved.push_back(c);
                }
                if (!ok) continue;

                // FAN TRIANGULATION for polygons with more than three corners.
                //
                // A quad `1 2 3 4` becomes triangles (0,1,2) and (0,2,3). This
                // is correct for convex faces, which .obj requires.
                for (size_t i = 1; i + 1 < resolved.size(); ++i) {
                    corners.push_back(resolved[0]);
                    corners.push_back(resolved[i]);
                    corners.push_back(resolved[i + 1]);
                }
            }
            // Every other keyword (o, g, s, usemtl, mtllib, ...) is ignored.
        }

        if (corners.empty()) return result;

        // -----------------------------------------------------------------
        // PASS 3: build vertices.
        // -----------------------------------------------------------------
        //
        // Each corner becomes one vertex. Corners that share a position but
        // differ in normal or texcoord are DIFFERENT vertices, which is
        // correct: the GPU cannot index position and normal separately.

        result.vertices.resize(corners.size());

        for (size_t i = 0; i < corners.size(); ++i) {
            const Corner& c = corners[i];
            Vertex& v = result.vertices[i];

            v.position = rawPositions[c.p];

            if (c.n >= 0) {
                v.normal = rawNormals[c.n];
            }
            // else: left at (0,0,0) for now; filled in below.

            v.uv = (c.t >= 0) ? rawTexcoords[c.t] : Vec2(0.0f, 0.0f);

            result.indices.push_back((uint32_t)i);
        }

        // -----------------------------------------------------------------
        // Missing normals: average the face normals that touch each position.
        // -----------------------------------------------------------------
        //
        // WHY THIS MATTERS: a model with no `vn` lines would otherwise render
        // completely black under any lighting, because every normal would be
        // zero and `dot(normal, lightDir)` would be zero.
        //
        // The face normal is the cross product of two edges. Accumulating it
        // into every corner that shares that position, then normalising, gives
        // smooth shading - which is what a loader is expected to do when the
        // file does not say otherwise.

        bool anyMissingNormal = false;
        for (size_t i = 0; i + 2 < result.vertices.size(); i += 3) {
            for (size_t k = 0; k < 3; ++k) {
                if (corners[i + k].n < 0) { anyMissingNormal = true; break; }
            }
            if (anyMissingNormal) break;
        }

        if (anyMissingNormal) {
            // Accumulate face normals into the vertices, grouped by POSITION so
            // corners at the same point share the accumulated value.
            std::vector<Vec3> accumulated(rawPositions.size(), Vec3(0, 0, 0));

            for (size_t i = 0; i + 2 < result.vertices.size(); i += 3) {
                Vec3 a = result.vertices[i].position;
                Vec3 b = result.vertices[i + 1].position;
                Vec3 c = result.vertices[i + 2].position;

                Vec3 faceNormal = (b - a).cross(c - a);

                // Add to the raw position index each corner came from.
                for (size_t k = 0; k < 3; ++k) {
                    int p = corners[i + k].p;
                    accumulated[p] = accumulated[p] + faceNormal;
                }
            }

            // Apply to any corner that did not have its own normal.
            for (size_t i = 0; i < corners.size(); ++i) {
                if (corners[i].n < 0) {
                    result.vertices[i].normal = accumulated[corners[i].p].normalised();
                }
            }
        }

        return result;
    }

    MeshData loadObj(const FileSystem::Path& path) {
        // FileSystem owns the reading; a missing file gives an empty string,
        // which parseObj turns into an empty MeshData.
        std::string text = FileSystem::readTextFile(path);
        if (text.empty()) return MeshData{};
        return parseObj(text);
    }

}
