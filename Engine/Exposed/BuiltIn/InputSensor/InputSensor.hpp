#pragma once

#include "../../../Core/Runtime/runtime.hpp"

// Vec3 - the mouse sensor's value type, and a Variant alternative so it is
// bindable.
#include "../../../Core/Math/math.h"

// ===========================================================================
// Engine/Exposed/BuiltIn/InputSensor/InputSensor.hpp - one sensor, one thing
// ===========================================================================
//
// THE RULE THIS FILE ESTABLISHES
// ------------------------------
// ONE InputSensor DETECTS ONE THING.
//
// Not one sensor with a dozen fields ("forward, backward, left, right,
// mouseX..."). Each sensor carries exactly ONE value:
//
//     InputKeySensorW      value: bool    "is W held?"
//     InputKeySensorA      value: bool    "is A held?"
//     InputMouseMovement   value: Vec3    "how far did the mouse move?"
//
// WHY THAT IS BETTER THAN ONE FAT SENSOR
// -------------------------------------
//  1. BINDING BECOMES EXACT. A binding says "this field follows that field".
//     With one fat sensor you would bind `sensor.forward` to one thing and
//     `sensor.left` to another, and both bindings point at the SAME node - so
//     "the sensor changed" is ambiguous. With one sensor per thing, a binding
//     names exactly one node and exactly one field, and the relationship is
//     1:1 in both directions.
//
//  2. SUBSCRIPTION IS FREE. A node that wants "W" listens for
//     InputKeySensorW::kChanged, and a node that wants the mouse listens for
//     InputMouseMovement::kChanged. Nobody receives events they do not care
//     about, and no bitmask has to be maintained per consumer.
//
//  3. IT COMPOSES. "W + Shift = sprint" is a rule over two sensors, not a
//     special case inside one sensor. Each sensor stays honest about one
//     physical thing.
//
// WHY A BASE CLASS AT ALL
// -----------------------
// So that "poll this and tell me if it changed" lives in ONE place. Without
// it, every sensor would repeat the same three lines (read the hardware,
// compare to last frame, emit if different) and one of them would eventually
// get the comparison wrong. The base class owns that logic; a subclass only
// answers "what is the value right now?".

// Base class for every input sensor.
//
// A subclass overrides poll() - which reads the actual hardware - and nothing
// else. The base class handles change detection, the value field, and the
// event emission.
PrimeExposedQuiet(InputSensor, Exposed) {
    public:
        // The one thing this sensor detects.
        //
        // bool here because key sensors are the common case: a key is held or
        // it is not. A subclass whose value is not a bool shadows this
        // deliberately and says why - see InputMouseMovement.
        bool value = false;

        // The event type this sensor emits when `value` changes.
        //
        // Each subclass declares its own, because "W was pressed" and "the
        // mouse moved" are different events and a listener subscribes to one
        // of them by name. Null means "emits nothing", which is what the base
        // class itself does.
        static const EventType* kChanged;

        InputSensor();
        virtual ~InputSensor();

        // Polls the hardware and emits if the value changed. Called once per
        // frame by the tree walk.
        virtual void update();

    protected:
        // Ask the hardware what the value is right now, and return it.
        //
        // A subclass implements ONLY this. Returning the raw reading (not
        // comparing it) is the whole contract - comparison is the base
        // class's job, done once, correctly, for every sensor.
        virtual bool poll();

        // What `value` was at the end of the previous frame, so this frame's
        // reading can be compared against it.
        bool previousValue = false;
};

// ---------------------------------------------------------------------------
// Keyboard sensors
// ---------------------------------------------------------------------------
//
// One class per key. The value is "is this key held right now?".
//
// WHY A CLASS PER KEY RATHER THAN ONE CLASS WITH A KEY CODE
// ---------------------------------------------------------
// Because the point is that each sensor is a NODE with its own handle, its own
// name in the log, and its own event type. "InputKeySensorW" appearing in a log
// line or a binding says exactly what it is; a class holding a key code does
// not, and the code would have to be stored somewhere anyway.

PrimeExposedQuiet(InputKeySensorW, InputSensor) {
    public:
        InputKeySensorW();
        virtual ~InputKeySensorW();
        static const EventType* kChanged;   // "W changed"
    protected:
        virtual bool poll() override;
};

PrimeExposedQuiet(InputKeySensorA, InputSensor) {
    public:
        InputKeySensorA();
        virtual ~InputKeySensorA();
        static const EventType* kChanged;   // "A changed"
    protected:
        virtual bool poll() override;
};

PrimeExposedQuiet(InputKeySensorS, InputSensor) {
    public:
        InputKeySensorS();
        virtual ~InputKeySensorS();
        static const EventType* kChanged;   // "S changed"
    protected:
        virtual bool poll() override;
};

PrimeExposedQuiet(InputKeySensorD, InputSensor) {
    public:
        InputKeySensorD();
        virtual ~InputKeySensorD();
        static const EventType* kChanged;   // "D changed"
    protected:
        virtual bool poll() override;
};

// ---------------------------------------------------------------------------
// Mouse movement sensor
// ---------------------------------------------------------------------------

// How far the mouse moved since the previous frame, in pixels.
//
// `value` is a Vec3 (a Variant alternative, so it is bindable):
//     x = horizontal movement this frame
//     y = vertical movement this frame
//     z = always 0, kept so a future scroll sensor has somewhere to go
//
// WHY THIS SHADOWS THE BASE `bool value`
// -------------------------------------
// The base class's `bool value` is right for a key, which is on-or-off. Mouse
// movement is not a state, it is a DELTA - so this subclass declares its own
// `Vec3 value` and the base's bool is never read. That is a deliberate shadow,
// not an accident: the alternative (one field that means different things per
// subclass) would be worse.
//
// WHY A DELTA AND NOT AN ABSOLUTE POSITION
// ----------------------------------------
// A camera controller wants "how far did the mouse move this frame", not
// "where is the cursor". An absolute position would make every consumer keep
// the previous position and subtract it - exactly the bookkeeping this sensor
// exists to do once.
PrimeExposedQuiet(InputMouseMovement, InputSensor) {
    public:
        Vec3 value = Vec3(0.0f, 0.0f, 0.0f);
        static const EventType* kChanged;   // "the mouse moved"
        InputMouseMovement();
        virtual ~InputMouseMovement();

        virtual void update() override;

    protected:
        // Unused for this sensor: update() reads the mouse directly, because
        // the value is a Vec3 rather than the base class's bool.
        virtual bool poll() override;
};
