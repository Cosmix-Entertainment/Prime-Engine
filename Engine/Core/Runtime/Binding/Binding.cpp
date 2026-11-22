#include "Binding.hpp"

#include "../../Log/Engine.hpp"
#include "../../Exposed/Exposed.hpp"

#include <cstring>

// Binding is where reflection, FieldType and Handle all pay off at once:
// reflection says which fields exist, FieldType says whether they are
// compatible, and Handle says whether the nodes are still alive.

std::vector<Binding>& bindingRegistry() {
    static std::vector<Binding> bindings;
    return bindings;
}

// ---------------------------------------------------------------------------
// Field lookup
// ---------------------------------------------------------------------------
//
// Find one FieldInfo by name on a node's type. Returns nullptr when the node is
// gone, the type was never reflected, or the field does not exist.
//
// This is the join between the two tables: the node gives us its Handle, the
// Handle gives us the object, the object's class name (via its type) gives us
// the TypeInfo, and the TypeInfo gives us the field list.
static const FieldInfo* findField(Exposed* node, const std::string& fieldName) {
    if (node == nullptr) return nullptr;

    // Which class is this node? The handle table records that, because
    // RequestCreate is the one place that knows the class name. See
    // HandleTable::setTypeName for why it does not live on Exposed.
    const char* typeName = handleTable().typeNameOf(node->getHandle());
    if (typeName == nullptr) return nullptr;

    const TypeInfo* info = findType(typeName);
    if (info == nullptr) return nullptr;

    for (const FieldInfo& f : info->fields) {
        if (fieldName == f.name) return &f;
    }
    return nullptr;
}

// ---------------------------------------------------------------------------
// Value movement
// ---------------------------------------------------------------------------
//
// One case per FieldType. Both ends have already been checked to be the same
// FieldType, so each branch reads and writes the same concrete type - which is
// what lets readAt/writeAt use a typed reference and copy std::string
// correctly instead of memcpy-ing its guts.
static void copyAt(Exposed* from, size_t fromOffset,
                   Exposed* to, size_t toOffset,
                   FieldType type) {
    switch (type) {
        case FieldType::Int:
            writeAt<int>(to, toOffset, readAt<int>(from, fromOffset));
            break;
        case FieldType::Float:
            writeAt<float>(to, toOffset, readAt<float>(from, fromOffset));
            break;
        case FieldType::Bool:
            writeAt<bool>(to, toOffset, readAt<bool>(from, fromOffset));
            break;
        case FieldType::String:
            writeAt<std::string>(to, toOffset, readAt<std::string>(from, fromOffset));
            break;
        case FieldType::Vec3:
            writeAt<Vec3>(to, toOffset, readAt<Vec3>(from, fromOffset));
            break;
        case FieldType::Mat4:
            writeAt<Mat4>(to, toOffset, readAt<Mat4>(from, fromOffset));
            break;
        case FieldType::Handle:
            writeAt<Handle>(to, toOffset, readAt<Handle>(from, fromOffset));
            break;
        case FieldType::Vec2:
            writeAt<Vec2>(to, toOffset, readAt<Vec2>(from, fromOffset));
            break;
        case FieldType::Empty:
            // Not bindable: the type is not one the engine can carry. The
            // binding should already have been refused, so reaching here means
            // something slipped through - say so rather than doing nothing.
            Prime::log("Binding", nullptr,
                "Internal error: copyAt reached an Empty field");
            break;
    }
}

// Read a field into a Variant, so two values of any type can be compared.
//
// Sync needs this because "did this side change?" must be asked without knowing
// the type at compile time. The switch is the same shape as copyAt's.
static Variant fieldValue(Exposed* node, size_t offset, FieldType type) {
    switch (type) {
        case FieldType::Int:    return readAt<int>(node, offset);
        case FieldType::Float:  return readAt<float>(node, offset);
        case FieldType::Bool:   return readAt<bool>(node, offset);
        case FieldType::String: return readAt<std::string>(node, offset);
        case FieldType::Vec3:   return readAt<Vec3>(node, offset);
        case FieldType::Mat4:   return readAt<Mat4>(node, offset);
        case FieldType::Handle: return readAt<Handle>(node, offset);
        case FieldType::Vec2:   return readAt<Vec2>(node, offset);
        case FieldType::Empty:  return Variant{};
    }
    return Variant{};
}

// ---------------------------------------------------------------------------
// Creating a binding
// ---------------------------------------------------------------------------
size_t bindField(Handle sourceNode, const char* sourceField,
                 Handle targetNode, const char* targetField,
                 BindingMode mode) {
    Binding b;
    b.sourceNode = sourceNode;
    b.sourceField = sourceField != nullptr ? sourceField : "";
    b.targetNode = targetNode;
    b.targetField = targetField != nullptr ? targetField : "";
    b.mode = mode;

    // Resolve both ends. A dead node means the binding can never work, so
    // refuse it up front rather than discovering that on the first frame.
    Exposed* src = handleTable().resolve(sourceNode);
    Exposed* dst = handleTable().resolve(targetNode);

    if (src == nullptr) {
        b.refused = true;
        b.reason = "source node is not alive";
    } else if (dst == nullptr) {
        b.refused = true;
        b.reason = "target node is not alive";
    } else {
        const FieldInfo* sf = findField(src, b.sourceField);
        const FieldInfo* tf = findField(dst, b.targetField);

        if (sf == nullptr) {
            b.refused = true;
            const char* tn = handleTable().typeNameOf(src->getHandle());
            b.reason = "source field '" + b.sourceField + "' not found on '" +
                       std::string(tn ? tn : "?") + "'";
        } else if (tf == nullptr) {
            b.refused = true;
            const char* tn = handleTable().typeNameOf(dst->getHandle());
            b.reason = "target field '" + b.targetField + "' not found on '" +
                       std::string(tn ? tn : "?") + "'";
        } else if (sf->type == FieldType::Empty || tf->type == FieldType::Empty) {
            b.refused = true;
            b.reason = "one of the fields has a type the engine cannot carry";
        } else if (sf->type != tf->type) {
            // THE IMPORTANT REFUSAL. Two different FieldTypes means the byte
            // layouts do not match, so a copy would corrupt memory. Refusing
            // here turns that into a named error at creation time.
            b.refused = true;
            b.reason = std::string("type mismatch: source is ") +
                       std::to_string((int)sf->type) + ", target is " +
                       std::to_string((int)tf->type);
        } else {
            // All the validation passed: the fields exist and their types
            // match. Cache what the per-frame path needs, so it never has to
            // look a field up by name again. Offsets are plain numbers, so
            // they survive any later reallocation of the type registry.
            b.sourceOffset = sf->offset;
            b.targetOffset = tf->offset;
            b.cachedType = sf->type;

            switch (mode) {
                case BindingMode::Copy:
                    // Nothing to set up. Copy does its work every frame.
                    break;

                case BindingMode::Once:
                    // Do the single write now, then retire. There is no reason
                    // to keep it in the per-frame walk.
                    copyAt(src, b.sourceOffset, dst, b.targetOffset, b.cachedType);
                    b.alive = false;
                    b.reason = "one-shot binding, already applied";
                    break;

                case BindingMode::Sync:
                    // Seed the remembered values with what the two sides hold
                    // NOW. Without this, the first applyBindings() would see
                    // both sides differing from an empty Variant, conclude both
                    // had changed, and copy source over target - silently
                    // discarding whatever the target was set to before the
                    // binding existed.
                    b.lastSource = fieldValue(src, b.sourceOffset, b.cachedType);
                    b.lastTarget = fieldValue(dst, b.targetOffset, b.cachedType);
                    break;
            }
        }
    }

    if (b.refused) {
        Prime::log("Binding", nullptr, "Refused binding %s.%s -> %s.%s : %s",
                   sourceNode.describe().c_str(), b.sourceField.c_str(),
                   targetNode.describe().c_str(), b.targetField.c_str(),
                   b.reason.c_str());
    } else if (mode != BindingMode::Once) {
        Prime::log("Binding", nullptr, "Bound %s.%s -> %s.%s",
                   sourceNode.describe().c_str(), b.sourceField.c_str(),
                   targetNode.describe().c_str(), b.targetField.c_str());
    }

    bindingRegistry().push_back(std::move(b));
    return bindingRegistry().size() - 1;
}

void unbind(size_t index) {
    if (index >= bindingRegistry().size()) return;
    bindingRegistry().erase(bindingRegistry().begin() + index);
}

// ---------------------------------------------------------------------------
// Running bindings
// ---------------------------------------------------------------------------
void applyBindings() {
    // THE HOT PATH. This runs every frame over every binding, so it does no
    // string comparison and no type-table lookup: the offsets and type tag
    // were resolved once in bindField and are cached on the Binding.
    //
    // The ONLY per-frame work that cannot be cached is resolving the two
    // handles, because node liveness is exactly the thing that changes. That
    // is two bounds checks and a generation compare per binding - the price of
    // not being able to dangle.
    for (Binding& b : bindingRegistry()) {
        if (b.refused || !b.alive) continue;

        Exposed* src = handleTable().resolve(b.sourceNode);
        Exposed* dst = handleTable().resolve(b.targetNode);

        if (src == nullptr || dst == nullptr) {
            b.alive = false;
            b.reason = src == nullptr ? "source node deleted" : "target node deleted";
            Prime::log("Binding", nullptr, "Binding %s.%s -> %s.%s died: %s",
                       b.sourceNode.describe().c_str(), b.sourceField.c_str(),
                       b.targetNode.describe().c_str(), b.targetField.c_str(),
                       b.reason.c_str());
            continue;
        }

        if (b.mode == BindingMode::Sync) {
            // SYNC: find out which side moved since last frame, and push that
            // side's value into the other.
            //
            // Read both current values as Variants so they can be compared
            // without knowing the type here. std::variant's operator== compares
            // the active alternative and its value, so two floats compare as
            // floats and two Vec3s compare component-wise.
            Variant nowSource = fieldValue(src, b.sourceOffset, b.cachedType);
            Variant nowTarget = fieldValue(dst, b.targetOffset, b.cachedType);

            bool sourceMoved = (nowSource != b.lastSource);
            bool targetMoved = (nowTarget != b.lastTarget);

            if (sourceMoved && targetMoved) {
                // Both changed in the same frame. Somebody has to win, and
                // choosing silently would be a trap. Source wins, and it is
                // documented here rather than left to whichever branch happens
                // to run first.
                Prime::log("Binding", nullptr,
                    "Sync conflict on %s.%s <-> %s.%s: both sides changed, source wins",
                    b.sourceNode.describe().c_str(), b.sourceField.c_str(),
                    b.targetNode.describe().c_str(), b.targetField.c_str());
                copyAt(src, b.sourceOffset, dst, b.targetOffset, b.cachedType);
                nowTarget = nowSource;
            } else if (sourceMoved) {
                copyAt(src, b.sourceOffset, dst, b.targetOffset, b.cachedType);
                nowTarget = nowSource;
            } else if (targetMoved) {
                // The reverse direction: target's value flows back to source.
                copyAt(dst, b.targetOffset, src, b.sourceOffset, b.cachedType);
                nowSource = nowTarget;
            }
            // If neither moved, there is nothing to do - the two sides are
            // already consistent, so this frame costs two reads and a compare.

            b.lastSource = nowSource;
            b.lastTarget = nowTarget;
        } else {
            // COPY: target follows source, unconditionally, every frame.
            copyAt(src, b.sourceOffset, dst, b.targetOffset, b.cachedType);
        }
    }
}

void reportBindings() {
    size_t alive = 0, refused = 0, dead = 0;
    for (const Binding& b : bindingRegistry()) {
        if (b.refused) ++refused;
        else if (!b.alive) ++dead;
        else ++alive;
    }
    Prime::log("Binding", nullptr,
        "%zu bindings: %zu alive, %zu refused, %zu dead",
        bindingRegistry().size(), alive, refused, dead);
}
