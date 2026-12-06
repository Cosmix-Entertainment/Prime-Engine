
#pragma once

#include "../../../Core/Registry/Registry.hpp"

#include "../../../Core/Exposed/Exposed.hpp"

#include "../../../Core/Math/math.hpp"

// ---------------------------------------------------------------------------
// Viewpoint - a camera POSE and LENS. Nothing else.
// ---------------------------------------------------------------------------
// A Viewpoint is deliberately dumb: it knows where an eye is and what lens it
// looks through, and nothing about how it got there. That is what lets a
// Script drive it - the script copies a Transform3D's position and rotation in,
// so walking, physics, an animation or a cutscene camera all become camera
// operators without knowing what a camera is.
//
// The whole Camera is therefore DATA, not a class: a reusable that lists a
// Viewpoint, a Transform3D and a Script. This node is one third of that and
// holds only the part that must be maths.
//
// NO 'const char* name' HERE - see Transform.hpp for why. Exposed owns a
// std::string name; redeclaring HIDES it and both members reflect as "name".
PrimeExposed(Viewpoint, Prime::Kinetic::Exposed) {

    public:
        // ---- POSE -------------------------------------------------------
        // Where the eye is. A script writes this from its Transform3D.
        Prime::Math::Vec3 position{};
        // DEGREES, matching Transform3D. The maths converts to radians
        // internally; degrees are what a person writes and what a script sends.
        Prime::Math::Vec3 rotation{};

        // ---- LENS -------------------------------------------------------
        // Vertical field of view in DEGREES. 60 is a normal eye-ish default.
        double fovY = 60.0;
        // Depth range. Near is not 0: a perspective divide by 0 is infinite, so
        // a near of 0 collapses everything onto the far plane.
        double nearZ = 0.1;
        double farZ = 1000.0;

        // ---- ASPECT -----------------------------------------------------
        // Set by whoever owns the screen (a Window), not by the script: the
        // script only moves the eye. Kept as a field so a script CAN set it.
        double aspect = 1.0;

        // ---- DERIVED ----------------------------------------------------
        // The combined projection * view matrix a renderer multiplies geometry
        // by. Public so the renderer can read it; nothing should write it by
        // hand - Rebuild() owns it.
        Prime::Math::Mat4 ViewProjection;

        Viewpoint();
        virtual ~Viewpoint();

        // Setters write a field and then Rebuild(), so a caller that uses them
        // gets the matrix immediately. They take doubles because a script sends
        // 64-bit numbers and the matrix is GPU-facing float.
        void SetPosition(double x, double y, double z);
        void SetRotation(double x, double y, double z);
        void SetFovY(double degrees);
        void SetAspect(double ratio);
        void SetNearFar(double nearPlane, double farPlane);

        // Return the stored values, never the matrix - see Transform3D for why
        // (reading angles back out of a matrix is lossy).
        Prime::Math::Vec3 GetPosition();
        Prime::Math::Vec3 GetRotation();

        // The eye's forward direction, derived from rotation. Exposed so a
        // renderer or probe can ask where the viewpoint looks without rebuilding
        // the matrix itself.
        Prime::Math::Vec3 Forward();

        // Process(), not update(): Exposed declares virtual Process() and
        // Update() calls it. A subclass defining update() is a DIFFERENT
        // function and never gets called.
        virtual void Process();

    private:
        // Composes ViewProjection from the current fields.
        void Rebuild();

        // The rotation field as a matrix, radians converted. One helper because
        // Rebuild and Forward both need it, and two copies of the same six-line
        // build is exactly what drifts apart.
        Prime::Math::Mat4 RotationMatrix();
};
