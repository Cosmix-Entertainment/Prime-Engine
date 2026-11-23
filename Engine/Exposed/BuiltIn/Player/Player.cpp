#include "Player.hpp"

#include <cmath>

// ---------------------------------------------------------------------------
// A WASD first-person camera controller, written as a composition node
// ---------------------------------------------------------------------------
//
// This file is where everything built so far pays off at once:
//   - RequestCreate with a parent, to build the component tree
//   - Handles, to hold those children safely
//   - InputSensor, for one-sensor-per-thing input
//   - Transform3D, as the player's position
//   - Camera, as the viewpoint it drives
//
// Nothing here touches SDL directly. The sensors own the hardware; Player only
// reads their values. That is the whole point of having sensors as nodes.

Player::Player() {
    SetName("Player");
}

Player::~Player() {
    TriggerCall("Deleted");
}

void Player::OnReady() {
    // Build the component tree.
    //
    // RequestCreate does spawn + type-name + attach in one call, so each line
    // below both creates the node and makes it a child of THIS player. That is
    // the pattern a Reusable will eventually generate from a declaration.
    cameraHandle    = RequestCreate("Camera",            "Player: camera",  getHandle());
    transformHandle = RequestCreate("Transform3D",       "Player: body",    getHandle());

    // One sensor per thing. Five separate nodes, not one fat input node.
    wHandle         = RequestCreate("InputKeySensorW",   "Player: input W", getHandle());
    aHandle         = RequestCreate("InputKeySensorA",   "Player: input A", getHandle());
    sHandle         = RequestCreate("InputKeySensorS",   "Player: input S", getHandle());
    dHandle         = RequestCreate("InputKeySensorD",   "Player: input D", getHandle());
    mouseHandle     = RequestCreate("InputMouseMovement","Player: look",    getHandle());

    // Put the player somewhere sensible to start: above the origin, looking
    // forward. A camera at exactly (0,0,0) looking at (0,0,-1) works, but
    // starting a little above the ground reads better.
    if (Transform3D* t = transform()) {
        t->position = Vec3(0.0f, 1.0f, 3.0f);
    }

    // Apply the starting orientation to the camera immediately, so the very
    // first frame is already correct rather than one frame stale.
    updateCamera();

    Prime::log("Player", getHandle().describe().c_str(),
        "Built %zu components", childCount());
}

bool Player::readKey(Handle sensor) const {
    // Resolve the sensor and read its `value`.
    //
    // A Handle, not a pointer: if the sensor has been deleted, resolve() gives
    // nullptr and this returns false - "the key is not held", which is the
    // honest answer when there is no sensor to ask.
    Exposed* node = handleTable().resolve(sensor);
    if (node == nullptr) return false;

    // static_cast is safe here because this handle was created as that class.
    InputSensor* s = static_cast<InputSensor*>(node);
    return s->value;
}

Camera* Player::camera() const {
    return static_cast<Camera*>(handleTable().resolve(cameraHandle));
}

Transform3D* Player::transform() const {
    return static_cast<Transform3D*>(handleTable().resolve(transformHandle));
}

void Player::setYaw(float radians) {
    yaw = radians;
    updateCamera();
}

void Player::setPitch(float radians) {
    // Same clamp as the mouse path. Without it, a caller could point the camera
    // straight up, `forward` would become parallel to `up`, lookAt's cross
    // product would degenerate, and the view matrix would fill with NaN.
    if (radians >  kMaxPitch) radians =  kMaxPitch;
    if (radians < -kMaxPitch) radians = -kMaxPitch;
    pitch = radians;
    updateCamera();
}

void Player::updateCamera() {
    Camera* cam = camera();
    Transform3D* t = transform();

    // With either piece missing there is nothing to drive. Both are optional
    // by design: a Player whose camera was deleted is not a crash, it is just
    // a player with nothing to look through.
    if (cam == nullptr || t == nullptr) return;

    // Where the camera sits: the player's position, raised to eye height.
    //
    // WHY A SEPARATE EYE HEIGHT: a player's transform marks where their FEET
    // are, which is what movement logic wants. A camera should be at head
    // height. Keeping those two ideas apart means the transform stays useful
    // for collision and ground checks later.
    Vec3 eye = t->position + Vec3(0.0f, 1.6f, 0.0f);

    // Which way the player is looking, from yaw and pitch.
    //
    // Standard spherical-to-cartesian:
    //   yaw   rotates around Y (left/right)
    //   pitch tilts up/down
    //
    // A yaw of 0 and a pitch of 0 gives (0,0,-1): looking down -Z, which is the
    // convention OpenGL and SDL's GPU pipeline use for "forward".
    float cp = std::cos(pitch);
    Vec3 forward(
        std::sin(yaw) * cp,
        std::sin(pitch),
        -std::cos(yaw) * cp
    );

    // The camera looks at a point one unit ahead of the eye. Camera stores an
    // eye/target pair rather than a direction, so a point is what it wants.
    cam->setPosition(eye);
    cam->setTarget(eye + forward);
}

void Player::update() {
    // -----------------------------------------------------------------
    // 1. Look: apply the mouse's movement to yaw and pitch
    // -----------------------------------------------------------------
    //
    // The mouse sensor holds this frame's delta in its Vec3 value. Reading the
    // value directly (rather than listening for its event) is deliberate: the
    // delta is only meaningful for the frame it was measured in, so consuming
    // it immediately is exactly right, and there is nothing to miss.
    if (Exposed* node = handleTable().resolve(mouseHandle)) {
        InputMouseMovement* mouse = static_cast<InputMouseMovement*>(node);

        yaw   += mouse->value.x * mouseSensitivity;
        pitch -= mouse->value.y * mouseSensitivity;   // minus: mouse up = look up

        // Clamp the pitch so the view cannot flip over the top.
        //
        // Without this, dragging the mouse far enough up makes `forward`
        // parallel to `up`, lookAt's cross product degenerates to zero, and the
        // view matrix fills with NaN - the camera goes blank or spins.
        if (pitch >  kMaxPitch) pitch =  kMaxPitch;
        if (pitch < -kMaxPitch) pitch = -kMaxPitch;
    }

    // -----------------------------------------------------------------
    // 2. Move: WASD, relative to where the player is facing
    // -----------------------------------------------------------------
    //
    // Each key contributes a direction; adding them lets W+D move diagonally.
    // The directions are built from YAW ONLY, not from the full look
    // direction: pressing W should walk forward along the ground, not fly up
    // into the sky when the player happens to be looking upwards.
    float forwardInput = (readKey(wHandle) ? 1.0f : 0.0f)
                       - (readKey(sHandle) ? 1.0f : 0.0f);
    float rightInput   = (readKey(dHandle) ? 1.0f : 0.0f)
                       - (readKey(aHandle) ? 1.0f : 0.0f);

    if (forwardInput != 0.0f || rightInput != 0.0f) {
        // Ground-plane forward and right, from yaw alone.
        Vec3 groundForward(std::sin(yaw), 0.0f, -std::cos(yaw));
        Vec3 groundRight(std::cos(yaw), 0.0f, std::sin(yaw));

        Vec3 move = groundForward * forwardInput + groundRight * rightInput;

        // Normalise so diagonal movement is not faster than straight movement.
        //
        // Without this, W+D gives a vector of length sqrt(2), so a player
        // holding two keys crosses the map ~41% faster than one holding one.
        // That is the classic "diagonal speed" bug.
        Vec3 normalised = move.normalised();

        // Multiply by deltaTime so speed is per SECOND, not per frame. The same
        // reasoning as Mesh's spin: at 144 Hz each step is smaller, so the
        // player crosses the same distance in the same wall-clock time.
        if (Transform3D* t = transform()) {
            t->position = t->position + normalised * (moveSpeed * PRuntimeInfo::deltaTime);
        }
    }

    // -----------------------------------------------------------------
    // 3. Push the new position and orientation into the camera
    // -----------------------------------------------------------------
    updateCamera();
}
