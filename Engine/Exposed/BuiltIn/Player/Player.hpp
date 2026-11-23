#pragma once

#include "../../../Core/Runtime/runtime.hpp"

#include "../../../Core/Math/math.h"

#include "../Camera/Camera.hpp"
#include "../InputSensor/InputSensor.hpp"
#include "../Transform3D/Transform3D.hpp"

// ===========================================================================
// Engine/Exposed/BuiltIn/Player/Player.hpp - a WASD camera controller
// ===========================================================================
//
// WHAT THIS IS
// ------------
// The first COMPOSITION node in Prime: a node that exists only to build other
// nodes and wire them together.
//
//     Player                       <- owns everything, drives the camera
//       ├─ Camera                  <- the viewpoint
//       ├─ Transform3D             <- where the player is (and faces)
//       ├─ InputKeySensorW         <- "is W held?"
//       ├─ InputKeySensorA
//       ├─ InputKeySensorS
//       ├─ InputKeySensorD
//       └─ InputMouseMovement      <- "how far did the mouse move?"
//
// WHY THIS IS NOT HARDCODED INTO Camera
// -------------------------------------
// A Camera is a viewpoint. It should not know what a keyboard is. Putting WASD
// handling inside Camera would mean every camera in every scene is forced to be
// a first-person player camera - and there is no way to have a camera that is
// static, or animated, or driven by a cutscene.
//
// So Camera stays dumb, and Player is the thing that knows how to drive it.
// Delete Player and Camera is still a perfectly usable camera.
//
// WHY THIS IS TEMPORARY, AND WHY THAT IS THE POINT
// ------------------------------------------------
// Player is a hand-written stand-in for what a REUSABLE will be: a named,
// declared bundle of components plus the logic that binds them. The user's plan
// is for Reusables to express exactly this shape - "a Camera should be a
// Reusable with a transform, a viewpoint, and some way to bind them together" -
// so Player is a working prototype of that idea, written by hand, before the
// declarative version exists.
//
// Everything Player does (spawn children, hold their handles, bind them, read
// them each frame) is what a Reusable will do from a declaration. When Reusables
// land, Player is deleted and its behaviour moves into a declaration.
//
// WHY HANDLES AND NOT POINTERS
// ----------------------------
// Every child is held as a Handle. A raw pointer would dangle the moment a
// child was deleted; a Handle resolves to nullptr instead. See Core/Exposed/subsystems/Handle.hpp.
PrimeExposed(Player, Exposed) {
    private:
        // The nodes this player owns, all children of this node.
        //
        // One handle per sensor, deliberately - each sensor detects one thing,
        // so each gets its own handle. A single "input" handle holding five
        // fields would make "which sensor changed?" ambiguous.
        Handle cameraHandle;
        Handle transformHandle;
        Handle wHandle;
        Handle aHandle;
        Handle sHandle;
        Handle dHandle;
        Handle mouseHandle;

        // Where the player is looking, as yaw and pitch in radians.
        //
        // WHY NOT REUSE Transform3D.rotation
        // ----------------------------------
        // Transform3D.rotation is an XYZ Euler triple meant for rendering an
        // object. A camera needs yaw-then-pitch applied in a specific order to
        // build a look direction, and pitch must be clamped so the view cannot
        // flip over the top. Keeping the two angles here, on the player, keeps
        // the clamping in one place and leaves the transform free to mean
        // whatever the scene wants it to mean.
        float yaw = 0.0f;
        float pitch = 0.0f;

        // How fast WASD moves, in world units per second.
        float moveSpeed = 3.0f;

        // How many radians of yaw/pitch per pixel of mouse movement.
        //
        // Small on purpose: a mouse can deliver hundreds of pixels in one
        // frame, and a large multiplier would whip the view around.
        float mouseSensitivity = 0.0025f;

        // How far the pitch can tilt before it is clamped, in radians.
        // Just under 90 degrees, so the camera never looks straight up or down
        // (where the look direction becomes parallel to `up` and the view
        // matrix degenerates).
        static constexpr float kMaxPitch = 1.5533f;   // ~89 degrees

        // Recompute the camera's eye and target from this player's transform
        // and its yaw/pitch. Called every frame after movement.
        void updateCamera();

        // Read a sensor's bool value. Returns false when the sensor is gone.
        bool readKey(Handle sensor) const;

    public:
        // Look direction control, for setting up a shot from code.
        //
        // WHY THESE EXIST: yaw and pitch are otherwise only ever changed by the
        // mouse sensor, which means a scene cannot aim the camera without a
        // human moving the mouse. A demo or a cutscene needs to place a view.
        //
        // pitch is clamped to kMaxPitch here, in one place, exactly as the mouse
        // path does - so a caller cannot produce a degenerate look direction.
        void setYaw(float radians);
        void setPitch(float radians);
        float getYaw() const { return yaw; }
        float getPitch() const { return pitch; }

        Player();
        virtual ~Player();

        // Builds the component list. Runs once, after this node is in the tree -
        // which is why the children are created here and not in the constructor.
        virtual void OnReady();

        // Reads the sensors and moves the camera.
        virtual void update();

        // The camera this player drives, or nullptr if it is gone.
        Camera* camera() const;

        // The transform this player moves, or nullptr if it is gone.
        Transform3D* transform() const;
};
