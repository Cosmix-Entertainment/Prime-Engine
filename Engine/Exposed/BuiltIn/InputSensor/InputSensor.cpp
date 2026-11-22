#include "InputSensor.hpp"

// SDL is where the keyboard and mouse state comes from. SDL.h is included here,
// in the .cpp, so that anything including InputSensor.hpp does not pull SDL in.
#include <SDL3/SDL.h>

// ---------------------------------------------------------------------------
// The base class: change detection in one place
// ---------------------------------------------------------------------------
//
// Every sensor does the same three things each frame:
//     1. read the hardware   (poll() - the subclass's job)
//     2. compare to last frame
//     3. emit if it changed
//
// Steps 2 and 3 are identical for every sensor, so they live here, written
// once. A subclass that got this wrong would be a subclass whose events fire
// every frame instead of on change - a bug that is easy to write and hard to
// notice, which is exactly why it is not left to each subclass.

const EventType* InputSensor::kChanged = nullptr;

InputSensor::InputSensor() {
    SetName("InputSensor");
}

InputSensor::~InputSensor() {
    TriggerCall("Deleted");
}

bool InputSensor::poll() {
    // The base class detects nothing on its own. A subclass that does not
    // override poll() therefore never changes value and never emits - honest,
    // rather than pretending to sense something.
    return value;
}

void InputSensor::update() {
    // Read the hardware.
    value = poll();

    // Compare against the previous frame. Emitting every frame regardless
    // would make an event useless: a listener could not tell "W was pressed"
    // from "W is still held".
    if (value != previousValue) {
        previousValue = value;

        // A sensor with no event type declared emits nothing. That is the base
        // class's state, and it is deliberate: "this sensor has no event" is
        // better than an event nobody can subscribe to.
        if (kChanged != nullptr) {
            emit(Event{kChanged, nullptr});
        }
    }
}

// ---------------------------------------------------------------------------
// Keyboard sensors
// ---------------------------------------------------------------------------
//
// SDL_GetKeyboardState returns a pointer to an array indexed by SDL_SCANCODE_*.
// It is refreshed by SDL_PumpEvents, which the window's update() does when it
// pumps the event queue - so by the time the tree ticks, the array is current.
//
// The array is indexed by SCANCODE, not keycode. A scancode is the physical
// key's position, so SDL_SCANCODE_W is the key where W sits on a US layout -
// which is what a game wants: the key the player's finger is on, regardless of
// what that key is labelled on their keyboard layout.

// The event types. Declared at namespace scope because that is how the event
// registry assigns ids, and because a listener refers to them by name.
//
// WHY ONE EVENT TYPE PER KEY: a node that cares about W subscribes to
// kInputWChanged and receives nothing else. Subscribing to a shared
// "any key changed" event would mean every listener waking for every keypress
// and having to filter - work that the subscription could have done once.
const EventType kInputWChanged = {"InputWChanged"};
const EventType kInputAChanged = {"InputAChanged"};
const EventType kInputSChanged = {"InputSChanged"};
const EventType kInputDChanged = {"InputDChanged"};
const EventType kInputMouseMoved = {"InputMouseMoved"};

const EventType* InputKeySensorW::kChanged = &kInputWChanged;
const EventType* InputKeySensorA::kChanged = &kInputAChanged;
const EventType* InputKeySensorS::kChanged = &kInputSChanged;
const EventType* InputKeySensorD::kChanged = &kInputDChanged;

InputKeySensorW::InputKeySensorW() { SetName("InputKeySensorW"); }
InputKeySensorW::~InputKeySensorW() { TriggerCall("Deleted"); }
bool InputKeySensorW::poll() {
    const bool* keys = SDL_GetKeyboardState(nullptr);
    return keys != nullptr && keys[SDL_SCANCODE_W];
}

InputKeySensorA::InputKeySensorA() { SetName("InputKeySensorA"); }
InputKeySensorA::~InputKeySensorA() { TriggerCall("Deleted"); }
bool InputKeySensorA::poll() {
    const bool* keys = SDL_GetKeyboardState(nullptr);
    return keys != nullptr && keys[SDL_SCANCODE_A];
}

InputKeySensorS::InputKeySensorS() { SetName("InputKeySensorS"); }
InputKeySensorS::~InputKeySensorS() { TriggerCall("Deleted"); }
bool InputKeySensorS::poll() {
    const bool* keys = SDL_GetKeyboardState(nullptr);
    return keys != nullptr && keys[SDL_SCANCODE_S];
}

InputKeySensorD::InputKeySensorD() { SetName("InputKeySensorD"); }
InputKeySensorD::~InputKeySensorD() { TriggerCall("Deleted"); }
bool InputKeySensorD::poll() {
    const bool* keys = SDL_GetKeyboardState(nullptr);
    return keys != nullptr && keys[SDL_SCANCODE_D];
}

// ---------------------------------------------------------------------------
// Mouse movement sensor
// ---------------------------------------------------------------------------

const EventType* InputMouseMovement::kChanged = &kInputMouseMoved;

InputMouseMovement::InputMouseMovement() { SetName("InputMouseMovement"); }
InputMouseMovement::~InputMouseMovement() { TriggerCall("Deleted"); }

bool InputMouseMovement::poll() {
    // Not used - update() below reads the mouse directly, because this
    // sensor's value is a Vec3 rather than the base class's bool.
    return false;
}

void InputMouseMovement::update() {
    // SDL_GetRelativeMouseState returns how far the mouse moved SINCE THE LAST
    // CALL, and resets its internal accumulator. That is exactly the delta this
    // sensor wants - and it is why the call must happen once per frame, not
    // once per reader. Two readers calling it would each get half the movement.
    //
    // SDL3 returns floats; SDL2 returned ints. Using the float form means
    // sub-pixel movement is preserved rather than truncated to 0.
    float dx = 0.0f;
    float dy = 0.0f;
    SDL_GetRelativeMouseState(&dx, &dy);

    Vec3 previous = value;
    value = Vec3(dx, dy, 0.0f);

    // Emit only when the mouse actually moved. A stationary mouse produces
    // (0,0) every frame, and firing an event for that would wake every camera
    // listener 60 times a second to do nothing.
    if (value != previous) {
        if (kChanged != nullptr) {
            emit(Event{kChanged, nullptr});
        }
    }
}
