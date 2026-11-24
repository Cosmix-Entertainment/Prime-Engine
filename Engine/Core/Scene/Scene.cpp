#include "Scene.hpp"

#include "../Registry/Reflection.hpp"
#include "../Runtime/runtime.hpp"
#include "../Log/Engine.hpp"

#include <cstdlib>
#include <sstream>
#include <string>
#include <vector>

// ===========================================================================
// Engine/Core/Scene/Scene.cpp - the scene serialiser
// ===========================================================================
//
// The format and its reasoning live in Scene.hpp. What is worth explaining HERE
// is the one design problem that is not obvious from the format: COMPONENTS ARE
// CREATED TWICE UNLESS YOU RECONCILE.
//
// A Mesh's position lives in a Transform3D COMPONENT, and that component is
// created by VisualInstance3D::OnReady() - automatically, the first time the
// node ticks. So a naive loader that recreates every saved child node gives a
// loaded Mesh TWO transforms: the auto-created one, and the saved one. The mesh
// would then use whichever came first and the saved position would be silently
// ignored - which looks like "the scene did not load" rather than "the loader
// duplicated a component".
//
// The fix: after creating a node, let OnReady() run, then for each saved child
// look for an ALREADY-PRESENT child of the same class that nothing has claimed
// yet, and apply the saved fields to THAT. Only if there is no such child does
// the loader create a new one. That handles the auto-created transform, and it
// works for any future auto-created component without a special case.

namespace Prime::Scene {

    namespace {

        // -------------------------------------------------------------------
        // Tokenising a line, WITH QUOTED STRINGS
        // -------------------------------------------------------------------
        //
        // The material and curve loaders split on whitespace, which is fine when
        // every value is a number. A scene needs strings - node names, which can
        // contain spaces ("Cube 1"). So this tokeniser understands double quotes
        // and strips them.
        //
        // Escapes inside quotes: \" and \\ . Those two are enough for a node
        // name; anything more would be inventing a format nobody asked for.
        std::vector<std::string> tokenise(const std::string& line) {
            std::vector<std::string> tokens;
            std::string current;
            bool inQuotes = false;
            bool haveToken = false;

            for (size_t i = 0; i < line.size(); ++i) {
                const char c = line[i];

                if (inQuotes) {
                    if (c == '\\' && i + 1 < line.size()) {
                        // Escaped character: take the next one literally.
                        ++i;
                        current.push_back(line[i]);
                    }
                    else if (c == '"') {
                        inQuotes = false;
                        // A closing quote ends the token even if a space follows.
                        tokens.push_back(current);
                        current.clear();
                        haveToken = false;
                    }
                    else {
                        current.push_back(c);
                    }
                    continue;
                }

                if (c == '#') {
                    // Comment: the rest of the line is ignored.
                    break;
                }

                if (c == '"') {
                    inQuotes = true;
                    haveToken = true;
                    continue;
                }

                if (c == ' ' || c == '\t' || c == '\r') {
                    if (haveToken) {
                        tokens.push_back(current);
                        current.clear();
                        haveToken = false;
                    }
                    continue;
                }

                current.push_back(c);
                haveToken = true;
            }

            if (haveToken) tokens.push_back(current);
            return tokens;
        }

        // Read `count` floats starting at tokens[index]. Returns false when the
        // line is too short or a token is not a number.
        bool readFloats(const std::vector<std::string>& tokens, size_t index,
                        int count, float* out) {
            if (tokens.size() < index + (size_t)count) return false;
            for (int i = 0; i < count; ++i) {
                const char* text = tokens[index + (size_t)i].c_str();
                char* end = nullptr;
                const float value = std::strtof(text, &end);
                if (end == text) return false;
                out[i] = value;
            }
            return true;
        }

        // -------------------------------------------------------------------
        // WRITING ONE FIELD
        // -------------------------------------------------------------------
        //
        // A switch on FieldType, matching the one in Binding.cpp. It has to be
        // the same shape because the two do the same job: turn a byte offset
        // plus a type tag into a value.
        void writeField(const Exposed* node, const FieldInfo& field,
                        std::ostringstream& out) {
            switch (field.type) {
                case FieldType::Int:
                    out << " " << readAt<int>(node, field.offset);
                    break;
                case FieldType::Float:
                    out << " " << readAt<float>(node, field.offset);
                    break;
                case FieldType::Bool:
                    // 1/0 rather than true/false: the reader is a number parser,
                    // and "1" needs no extra branch on the way back in.
                    out << " " << (readAt<bool>(node, field.offset) ? 1 : 0);
                    break;
                case FieldType::String: {
                    // QUOTED, because a string can contain spaces. Quotes and
                    // backslashes inside it are escaped, matching the tokeniser.
                    const std::string& value = readAt<std::string>(node, field.offset);
                    out << " \"";
                    for (char c : value) {
                        if (c == '"' || c == '\\') out << '\\';
                        out << c;
                    }
                    out << "\"";
                    break;
                }
                case FieldType::Vec3: {
                    const Vec3 v = readAt<Vec3>(node, field.offset);
                    out << " " << v.x << " " << v.y << " " << v.z;
                    break;
                }
                case FieldType::Vec2: {
                    const Vec2 v = readAt<Vec2>(node, field.offset);
                    out << " " << v.x << " " << v.y;
                    break;
                }
                case FieldType::Mat4: {
                    const Mat4 m = readAt<Mat4>(node, field.offset);
                    for (int i = 0; i < 16; ++i) out << " " << m.m[i];
                    break;
                }
                case FieldType::Handle:
                case FieldType::Empty:
                    // NEVER WRITTEN. A Handle is a runtime slot index - writing
                    // it to a file and reading it back would name whatever
                    // occupies that slot next, which is a dangling reference that
                    // looks like valid data. See Scene.hpp.
                    break;
            }
        }

        // -------------------------------------------------------------------
        // WRITING ONE NODE (recursive)
        // -------------------------------------------------------------------
        void writeNode(const Exposed* node, std::ostringstream& out, int depth) {
            if (node == nullptr) return;

            const std::string indent((size_t)depth * 2, ' ');

            // The class name comes from the runtime table, because that is the
            // only place it exists - it is recorded by RequestCreate, which is
            // the one call that knows which class it made.
            const char* type = handleTable().typeNameOf(node->getHandle());
            if (type == nullptr) type = "Exposed";   // hand-built node: no class

            out << indent << "node \"" << type << "\" \"";

            // Escape the node's name the same way as a string field.
            for (char c : node->GetName()) {
                if (c == '"' || c == '\\') out << '\\';
                out << c;
            }
            out << "\"\n";

            // Every reflected field, in declaration order.
            const TypeInfo* info = findType(type);
            if (info != nullptr) {
                for (const FieldInfo& field : info->fields) {
                    if (field.type == FieldType::Handle ||
                        field.type == FieldType::Empty) continue;

                    out << indent << "  field " << field.name;
                    writeField(node, field, out);
                    out << "\n";
                }
            }

            // Children, recursively. This is what makes components and nested
            // nodes save with the same code - there is no "also save the
            // transform" special case.
            for (const auto& child : node->getChildren()) {
                writeNode(child.get(), out, depth + 1);
            }

            out << indent << "end\n";
        }

        // -------------------------------------------------------------------
        // READING ONE FIELD
        // -------------------------------------------------------------------
        bool readField(Exposed* node, const FieldInfo& field,
                       const std::vector<std::string>& tokens, size_t valueIndex) {
            float values[16] = { 0 };

            switch (field.type) {
                case FieldType::Int: {
                    if (!readFloats(tokens, valueIndex, 1, values)) return false;
                    writeAt<int>(node, field.offset, (int)values[0]);
                    return true;
                }
                case FieldType::Float: {
                    if (!readFloats(tokens, valueIndex, 1, values)) return false;
                    writeAt<float>(node, field.offset, values[0]);
                    return true;
                }
                case FieldType::Bool: {
                    if (!readFloats(tokens, valueIndex, 1, values)) return false;
                    writeAt<bool>(node, field.offset, values[0] != 0.0f);
                    return true;
                }
                case FieldType::String: {
                    if (tokens.size() <= valueIndex) return false;
                    writeAt<std::string>(node, field.offset, tokens[valueIndex]);
                    return true;
                }
                case FieldType::Vec3: {
                    if (!readFloats(tokens, valueIndex, 3, values)) return false;
                    writeAt<Vec3>(node, field.offset,
                                  Vec3(values[0], values[1], values[2]));
                    return true;
                }
                case FieldType::Vec2: {
                    if (!readFloats(tokens, valueIndex, 2, values)) return false;
                    writeAt<Vec2>(node, field.offset, Vec2(values[0], values[1]));
                    return true;
                }
                case FieldType::Mat4: {
                    if (!readFloats(tokens, valueIndex, 16, values)) return false;
                    Mat4 m;
                    for (int i = 0; i < 16; ++i) m.m[i] = values[i];
                    writeAt<Mat4>(node, field.offset, m);
                    return true;
                }
                case FieldType::Handle:
                case FieldType::Empty:
                    // Never written, so never read. Reaching here means the file
                    // has a handle line, which this loader ignores rather than
                    // trusting.
                    return false;
            }
            return false;
        }

        // -------------------------------------------------------------------
        // RECONCILING AN AUTO-CREATED CHILD
        // -------------------------------------------------------------------
        //
        // The problem this solves is at the top of this file: OnReady() creates
        // components automatically, so a loaded Mesh already has a Transform3D
        // by the time its saved children are replayed. Creating another would
        // give it two, and the saved position would be silently ignored.
        //
        // Returns an existing child of the given class that nothing has claimed
        // yet, or nullptr.
        Exposed* findUnclaimedChild(Exposed* parent, const char* type,
                                    const std::vector<Handle>& claimed) {
            if (parent == nullptr || type == nullptr) return nullptr;

            for (const auto& child : parent->getChildren()) {
                if (child == nullptr) continue;

                const char* childType = handleTable().typeNameOf(child->getHandle());
                if (childType == nullptr || std::string(childType) != type) continue;

                // Already claimed by an earlier saved node?
                bool isClaimed = false;
                for (const Handle& h : claimed) {
                    if (h == child->getHandle()) { isClaimed = true; break; }
                }
                if (isClaimed) continue;

                return child.get();
            }
            return nullptr;
        }

        // -------------------------------------------------------------------
        // READING ONE NODE (recursive descent)
        // -------------------------------------------------------------------
        //
        // Consumes lines from `lines` starting at `pos`, up to and including the
        // matching `end`. Returns how many nodes it created.
        int readNode(const std::vector<std::vector<std::string>>& lines,
                     size_t& pos, Exposed* parent,
                     std::vector<Handle>& claimed) {
            // The `node` line itself: node "Type" "Name"
            const std::vector<std::string>& header = lines[pos];
            if (header.size() < 3) return 0;

            const std::string& type = header[1];
            const std::string& name = header[2];
            ++pos;

            // Is there already an auto-created child of this class to reuse?
            Exposed* node = findUnclaimedChild(parent, type.c_str(), claimed);
            Handle handle;

            if (node != nullptr) {
                // REUSED. This is the auto-created transform (or any future
                // auto-created component). Its fields are about to be
                // overwritten with the saved values.
                handle = node->getHandle();
            }
            else {
                // CREATE. The `where` argument is only used in log lines, so the
                // scene path is the honest thing to record there.
                handle = RequestCreate(type.c_str(), "Scene load", parent->getHandle());
                if (!handle.valid()) {
                    // Unknown class. Skip its whole body rather than leaving the
                    // parser out of step with the file.
                    int depth = 1;
                    while (pos < lines.size() && depth > 0) {
                        const std::vector<std::string>& l = lines[pos];
                        if (!l.empty()) {
                            if (l[0] == "node") ++depth;
                            else if (l[0] == "end") --depth;
                        }
                        ++pos;
                    }
                    return 0;
                }
                node = handleTable().resolve(handle);
            }

            claimed.push_back(handle);

            // RUN OnReady NOW.
            //
            // WHY BEFORE THE FIELDS: OnReady() creates components, and one of
            // those components may be the very node whose fields come next. If
            // fields were applied first, the auto-created component would then
            // appear and overwrite what was just set. Running it first means
            // everything that exists is visible to the reconciliation above.
            if (node != nullptr) node->ready();

            // The name is restored AFTER creation, because RequestCreate only
            // knows the CLASS name - it has no idea what the file called this
            // particular node.
            if (node != nullptr) node->SetName(name);

            int created = (handle.valid() ? 1 : 0);

            // Fields, then children, then `end`.
            while (pos < lines.size()) {
                const std::vector<std::string>& line = lines[pos];

                if (line.empty()) { ++pos; continue; }

                if (line[0] == "field") {
                    if (line.size() >= 2 && node != nullptr) {
                        const TypeInfo* info = findType(type.c_str());
                        if (info != nullptr) {
                            for (const FieldInfo& field : info->fields) {
                                if (std::string(field.name) != line[1]) continue;
                                readField(node, field, line, 2);
                                break;
                            }
                        }
                    }
                    ++pos;
                }
                else if (line[0] == "node") {
                    created += readNode(lines, pos, node, claimed);
                }
                else if (line[0] == "end") {
                    ++pos;
                    break;
                }
                else {
                    // Unknown directive: skip it rather than failing. Same rule
                    // as every other loader here - a file from a future version
                    // must still load.
                    ++pos;
                }
            }

            return created;
        }

    } // namespace

    // -----------------------------------------------------------------------
    // Public entry points
    // -----------------------------------------------------------------------

    std::string serialiseScene(const Exposed* root) {
        std::ostringstream out;
        out << "# Prime-Engine scene\n";

        if (root == nullptr) return out.str();

        // The ROOT'S CHILDREN, not the root itself. The root is the container
        // the engine owns; recreating it on load would give you two of them.
        for (const auto& child : root->getChildren()) {
            writeNode(child.get(), out, 0);
        }
        return out.str();
    }

    int deserialiseScene(const std::string& text, Exposed* parent) {
        if (parent == nullptr) return 0;

        // Pre-split every line into tokens. One pass, then the recursive descent
        // works on a simple vector - much easier to follow than re-reading a
        // stream from inside a recursion.
        std::vector<std::vector<std::string>> lines;
        std::istringstream stream(text);
        std::string line;
        while (std::getline(stream, line)) {
            lines.push_back(tokenise(line));
        }

        std::vector<Handle> claimed;
        int created = 0;
        size_t pos = 0;

        while (pos < lines.size()) {
            const std::vector<std::string>& tokens = lines[pos];
            if (tokens.empty()) { ++pos; continue; }

            if (tokens[0] == "node") {
                created += readNode(lines, pos, parent, claimed);
            }
            else {
                // A stray line between top-level nodes (a comment, a future
                // directive). Skip it.
                ++pos;
            }
        }

        return created;
    }

    bool saveScene(const Exposed* root, const FileSystem::Path& path) {
        const std::string text = serialiseScene(root);

        if (!FileSystem::writeTextFile(path, text)) {
            Prime::log("Scene", path.str().c_str(), "Could Not Write File");
            return false;
        }

        Prime::log("Scene", path.str().c_str(), "Saved (%zu bytes)", text.size());
        return true;
    }

    int loadScene(const FileSystem::Path& path, Exposed* parent) {
        const std::string text = FileSystem::readTextFile(path);

        if (text.empty()) {
            Prime::log("Scene", path.str().c_str(), "File Empty Or Unreadable");
            return 0;
        }

        const int created = deserialiseScene(text, parent);
        Prime::log("Scene", path.str().c_str(), "Loaded %d nodes", created);
        return created;
    }

}
