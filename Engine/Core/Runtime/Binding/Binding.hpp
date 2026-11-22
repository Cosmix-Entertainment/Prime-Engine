#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "../../Exposed/subsystems/Handle.hpp"
#include "../../Registry/Reflection.hpp"
#include "../../Types/Variant.hpp"

// ===========================================================================
// Engine/Core/Runtime/Binding/Binding.hpp - one node's field follows another's
// ===========================================================================
//
// WHAT A BINDING IS
// -----------------
// A binding names two fields on two nodes and says "keep these equal". Every
// frame, before simulation runs, the source field is read and written into the
// target field. That is the whole mechanism.
//
//     Binding b;
//     b.sourceNode = cameraHandle;
//     b.sourceField = "fovYDegrees";
//     b.targetNode = viewportHandle;
//     b.targetField = "fovYDegrees";
//
// WHY IT IS NOT A TEMPLATE
// ------------------------
// The fields are chosen at RUNTIME - a config file, a script, or a user picking
// them in an editor. The compiler cannot know which pair will be bound, so the
// binding has to work through reflection: look up the field by name, read it as
// whatever its FieldType says, write it as whatever the other one says.
//
// WHY HANDLES AND NOT POINTERS
// ----------------------------
// Both ends are Handles. If either node is deleted, resolve() returns nullptr
// and the binding reports itself dead instead of writing through a dangling
// pointer. That is the property a raw pointer cannot give - and it is exactly
// what made GetView() unsafe.
//
// WHY THE TYPE CHECK COMES FIRST
// ------------------------------
// Both FieldInfos carry a FieldType tag. If they disagree, the binding is
// REFUSED at creation and never runs. This is deliberate: a float bound to a
// Vec3 would otherwise copy the wrong bytes and corrupt memory silently. A
// refused binding is a bug report; a corrupt write is a mystery.

// Which way a binding moves data.
enum class BindingMode {
    // Target follows source every frame. The normal case.
    Copy,

    // Source and target keep the same value, in BOTH directions: whichever one
    // changed since last frame wins, and its new value is written to the other.
    // Useful for two views of one setting (a slider and a number field).
    //
    // WHY THIS NEEDS REMEMBERED VALUES: without them, "who changed?" is
    // unanswerable - both sides hold different values and neither is obviously
    // newer. So the binding remembers both values as of last frame and compares:
    // whichever one differs from its remembered value is the one that moved.
    // If both moved, the source wins (a documented tie-break, not an accident).
    Sync,

    // Source is written into target ONCE, when the binding is created, and
    // never again. Useful for initialisation ("start where that one started").
    Once,
};

// One binding. Plain data - it holds no pointers, only handles and names.
struct Binding {
    Handle sourceNode;
    std::string sourceField;

    Handle targetNode;
    std::string targetField;

    BindingMode mode = BindingMode::Copy;

    // Sync only: both sides' values as of the end of the last frame. Used to
    // tell which side changed. Held as a Variant so any bindable type works.
    //
    // Copy mode leaves these empty - it never needs to know who changed.
    Variant lastSource;
    Variant lastTarget;

    // Cleared when either end's node has been deleted. A dead binding is kept
    // in the list rather than removed, so that the reason it stopped working
    // is still visible.
    bool alive = true;

    // Set when the binding was refused at creation (type mismatch, missing
    // field, dead node). The reason string says which.
    bool refused = false;
    std::string reason;

    // -----------------------------------------------------------------
    // Cached resolution - the per-frame hot path
    // -----------------------------------------------------------------
    //
    // WHAT IS CACHED AND WHY NOT A FieldInfo*
    // --------------------------------------
    // The obvious cache is a `const FieldInfo*` per end. That is a mistake:
    // FieldInfo lives inside a TypeInfo, and TypeInfo lives inside a
    // std::vector. Every further registerType() call can REALLOCATE that
    // vector and move every TypeInfo, invalidating every cached pointer at
    // once - silently, since nothing would crash until the memory was reused.
    //
    // Offsets are copied by value instead. A size_t cannot dangle, cannot be
    // invalidated by a reallocation, and is all the copy kernel needs.
    //
    // The type tag is cached for the same reason: it is a plain enum, so it
    // cannot go stale either.
    size_t sourceOffset = 0;
    size_t targetOffset = 0;
    FieldType cachedType = FieldType::Empty;
};

// ---------------------------------------------------------------------------
// The binding table
// ---------------------------------------------------------------------------
//
// A function-local static, same reasoning as GetRoot() and handleTable().

std::vector<Binding>& bindingRegistry();

// ---------------------------------------------------------------------------
// Creating a binding
// ---------------------------------------------------------------------------
//
// Returns an index into bindingRegistry() so the caller can inspect or remove
// it. A refused binding still gets an index - it is recorded with
// refused = true and a reason, so the failure is visible rather than silent.

// Bind two fields by name. `mode` defaults to Copy.
size_t bindField(Handle sourceNode, const char* sourceField,
                 Handle targetNode, const char* targetField,
                 BindingMode mode = BindingMode::Copy);

// Remove a binding by index. Indices shift, so this is for explicit teardown
// rather than per-frame use.
void unbind(size_t index);

// ---------------------------------------------------------------------------
// Running bindings
// ---------------------------------------------------------------------------
//
// applyBindings() is called once per frame, BEFORE simulation, so that
// simulation sees already-updated values. It walks every live binding, checks
// both ends still resolve, and moves the value.
//
// It also updates `alive`: a binding whose node has been deleted is marked dead
// here, which is where the handle indirection pays for itself.
void applyBindings();

// How many bindings are alive / refused / dead. Diagnostic.
void reportBindings();
