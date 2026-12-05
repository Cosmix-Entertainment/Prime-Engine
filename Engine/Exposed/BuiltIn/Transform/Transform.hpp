
#pragma once

#include "../../../Core/Registry/Registry.hpp"

#include "../../../Core/Exposed/Exposed.hpp"

#include "../../../Core/Math/math.hpp"

// Free: this transform only moves itself.
// Hierarchy: this is THE transform that places its owner in the tree, so the
// owner's children follow it. Only a Hierarchy transform is walked for
// composition - a Free one is a viewpoint, a script offset, anything local.
enum class TransformMode {
    Free,
    Hierarchy
};

PrimeExposed(Transform3D, Prime::Kinetic::Exposed) {
    
    // NO 'const char* name' here. Exposed owns a std::string name; redeclaring
    // it does not override, it HIDES - and the compiler says nothing. Worse now
    // that fields are reflected: both members are named "name", so the map entry
    // would hold whichever the reflection walked, and TriggerCall reads
    // Exposed::name while GetProperty("name") hands back the other one.
    public:
        // ---- SOURCE OF TRUTH --------------------------------------------
        // The matrix is DERIVED from these three, never the other way round.
        // Why: reading angles back out of a matrix is lossy - gimbal lock
        // collapses two axes into one, and a negative scale flips handedness so
        // the angles come out wrong. Keeping the three values means
        // GetPosition/GetRotation can always answer exactly what was set.
        Prime::Math::Vec3 position{};
        // DEGREES, not radians. Radians are what the maths uses internally, but
        // degrees are what a person writes and what a script sends.
        Prime::Math::Vec3 rotation{};
        Prime::Math::Vec3 scaleFactor{ 1, 1, 1 };

        // ---- DERIVED ----------------------------------------------------
        // Rebuilt by Rebuild() every time the three above change. Public so a
        // renderer can read it, but nothing should write it by hand - use the
        // setters, which rebuild it.
        Prime::Math::Mat4 WorldMatrix;

        // Free by default: a transform nobody configured should not grab the
        // scene tree. Kinetic sets Hierarchy when it attaches one as the
        // owner's placing transform.
        TransformMode type = TransformMode::Free;

        Transform3D();
        virtual ~Transform3D();

        // The setters write a field and then Rebuild(). They take doubles
        // because a script sends 64-bit numbers; the fields are float because
        // the matrix is GPU-facing.
        void SetPosition(double x, double y, double z);
        void SetRotation(double x, double y, double z);
        void SetScale(double x, double y, double z);

        // Return the stored values, not the matrix - see the note above.
        Prime::Math::Vec3 GetPosition();
        Prime::Math::Vec3 GetRotation();
        Prime::Math::Vec3 GetScale();

        // Process(), not update(): Exposed declares virtual Process() and
        // Update() calls it. A subclass defining update() is a DIFFERENT
        // function and simply never gets called.
        virtual void Process();

    private:
        // Composes position, rotation and scale into WorldMatrix. Private: the
        // only correct time to call it is right after changing a field, so
        // nothing outside should reach for it.
        void Rebuild();

};
