#pragma once

#include "../../../Core/Runtime/runtime.hpp"

// Vec2/Vec3, and std::string for stringValue. Core/Math/math.h is a plain
// header wite dependencies, so including it here drags nothing in.
#include "../../../Core/Math/math.h"

#include <string>

// ===========================================================================
// Engine/Exposed/BuiltIn/DataSource/DataSource.hpp - a node that just holds data
// ===========================================================================
//
// WHAT THIS IS FOR
// ----------------
// Some values belong to no particular node. A game's score, a difficulty
// setting, "is the door open?", the current time of day - none of those are a
// position, a mesh, or a camera, but something in the scene needs to read them.
//
// Before DataSource, such a value had to live on whichever node happened to
// care about it, so two nodes that needed the same value could not share it.
// A DataSource is the node that owns a value so anything can BIND to it:
//
//     DataSource (floatValue = 2.09)
//          ^
//          | bindField(..., BindingMode::Copy)
//          |
//     Mesh (spinSpeed)
//
// That is the whole idea: a node whose only job is to be bindable.
//
// WHY IT IS CALLED DataSource AND NOT Data
// ----------------------------------------
// "Data" as a class name reads like a keyword or a struct, not a node in a
// tree. "DataSource" says what it does: a source of data other nodes draw
// from. The name also leaves room for a future DataSink if the concept grows.
//
// WHY IT IS DELIBERATELY MINIMAL
// ------------------------------
// One field per bindable type, nothing else. No named slots, no serialisation,
// no dependency graph, no change notifications beyond what binding already
// provides.
//
// The richer design - named slots, typed declarations, saving and loading, and
// a DataSourceResource so a DataSource can be shared like an asset - is
// deliberately NOT here yet. It belongs with the Resource system: the moment a
// DataSource can be saved to disk it becomes an asset, and assets need
// identity, caching and reference counting. Building that now would guess at a
// shape before the Resource design exists.
//
// So this node exists, it works, and it is small enough that replacing its
// internals later touches nothing but this file. Every field below is a type
// the engine can already carry (see FieldType in Core/Registry/Reflection.hpp), so all
// of them are bindable today.
PrimeExposed(DataSource, Exposed) {

    public:

        // One value per type the engine can carry. A consumer binds to
        // whichever one it needs; the others simply sit unused.
        //
        // WHY ONE OF EACH RATHER THAN A Variant: a Variant is not a bindable
        // field type (classify() returns FieldType::Empty for it), so a
        // Variant-valued field could not be bound. Typed fields keep every
        // value bindable, which is the entire point of this node.

        int         intValue    = 0;
        float       floatValue  = 0.0f;
        bool        boolValue   = false;
        std::string stringValue;

        Vec2        vec2Value   = Vec2(0.0f, 0.0f);
        Vec3        vec3Value   = Vec3(0.0f, 0.0f, 0.0f);

        DataSource();
        virtual ~DataSource();

};
