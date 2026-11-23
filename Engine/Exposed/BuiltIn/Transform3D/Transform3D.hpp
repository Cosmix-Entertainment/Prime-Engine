
#pragma once

#include "../../../Core/Runtime/runtime.hpp"

// Vec3 - the field type. math.h is a plain header with no engine dependencies,
// so including it here drags nothing in.
#include "../../../Core/Math/math.h"

// Where a node sits, faces, and how big it is - in three dimensions.
//
// WHY Transform3D AND NOT Transform
// ---------------------------------
// Prime may support 2D games as well. If there were only a `Transform`, adding
// 2D later would mean either overloading that name or inventing a confusing
// alternative. Reserving the name now costs nothing: a future Transform2D sits
// beside this one with the same field names but Vec2 types.
//
// WHY Vec3 AND NOT long double x/y/z
// ----------------------------------
// The old fields were three `long double`s. They could not be bound: `long
// double` is not a Variant alternative, so classify() returned FieldType::Empty
// and every attempt to bind them was refused. Vec3 IS an alternative, so these
// fields are bindable - which is the whole point of this class existing.
//
// WHAT THIS IS AND IS NOT
// -----------------------
// A Transform3D is a COMPONENT, not a node. A Mesh HAS one (as a child), rather
// than BEING one. That distinction is what makes it possible for a parent's
// transform to compose with a child's later on: the component is a separate
// object that binding can reach, instead of position being welded into the
// drawable's own type.
PrimeExposed(Transform3D, Exposed) {
    public:
        // Where this node is in the world.
        Vec3 position    = Vec3(0.0f, 0.0f, 0.0f);

        // Orientation in radians, applied XYZ in that order.
        Vec3 rotation    = Vec3(0.0f, 0.0f, 0.0f);

        // Per-axis size multiplier. (1,1,1) is unchanged.
        Vec3 scaleFactor = Vec3(1.0f, 1.0f, 1.0f);

        Transform3D();
        virtual ~Transform3D();

        // Deliberately empty. See the note in Transform3D.cpp: a transform does
        // not compute anything per frame, and it CANNOT do parent->child
        // composition - it cannot see its owner's ancestors. Composition lives
        // in VisualInstance3D::worldMatrix().
        virtual void update();

        // ---- THIS COMPONENT'S OWN MATRIX ----
        //
        // translate * rotate * scale, the standard order: scale the object, turn
        // it, then put it somewhere. Reversed, a rotation would also rotate the
        // translation and the object would orbit its own origin.
        //
        // WHY THIS LIVES HERE AND NOT IN Mesh: the matrix IS the transform's
        // meaning, and it was previously built inside Mesh as a static helper -
        // which meant any other node wanting a transform (a light, a camera, a
        // future group node) had to copy that code. Putting it on the component
        // makes it available to every node that owns one, with no duplication.
        //
        // Rotation is applied X, then Y, then Z.
        //
        // NOTE ON HANDEDNESS: this engine's Y rotation sends +X toward +Z, which
        // is the opposite of the standard right-handed convention (+90 about Y
        // gives (0,0,-1)). Every existing rotation in the engine - mesh spin,
        // player yaw - is tuned against this convention, so it must not be
        // changed casually. Documented, not "fixed".
        Mat4 matrix() const;

        // This component's matrix COMPOSED with an ancestor's world matrix.
        //
        // `world = parentWorld * local`. Order is not symmetric: swapping it
        // rotates the parent about the CHILD's origin, so the scene appears to
        // pivot around each object instead of each object pivoting inside the
        // scene.
        //
        // parentWorld == nullptr means "no ancestor", which is identical to
        // identity - so a top-level node behaves exactly as it did before
        // composition existed.
        Mat4 worldMatrix(const Mat4* parentWorld) const;
};
