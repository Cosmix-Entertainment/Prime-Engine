#include "VisualInstance3D.hpp"

// The real definition, needed to call transform()->matrix(). The header only
// forward-declares Transform3D because it holds a pointer, not a value.
#include "../BuiltIn/Transform3D/Transform3D.hpp"

VisualInstance3D::VisualInstance3D() {}

VisualInstance3D::~VisualInstance3D() {}

void VisualInstance3D::beginFrame(FrameContext* ctx) {
    // Nothing by default. Only a frame owner (a window) does anything here.
    (void)ctx;
}

void VisualInstance3D::draw(FrameContext* ctx) {
    // Nothing by default. Subclasses that render override this.
    (void)ctx;
}

FrameContext VisualInstance3D::childFrameContext(FrameContext* incoming) {
    // Default: pass the context straight through. A node that is not itself a
    // viewpoint does not change what its children project against.
    //
    // Returned by value rather than pointer because the caller owns the result:
    // a window constructs its own FrameContext to hand down, and there is
    // nothing to point at. FrameContext is small (one pointer today), so the
    // copy is free.
    if (incoming == nullptr) return FrameContext{};
    return *incoming;
}

void VisualInstance3D::endFrame(FrameContext* ctx) {
    // Nothing by default. Only nodes that must act after their children have
    // drawn - a window submitting its command buffer and presenting - override
    // this.
    (void)ctx;
}

void VisualInstance3D::OnReady() {
    // Create this node's Transform3D component.
    //
    // WHY HERE AND NOT IN THE CONSTRUCTOR: during construction the object is not
    // fully built (its most-derived type does not exist yet) and it has no
    // parent, so RequestCreate could not attach anything to it. OnReady runs once
    // the node is complete and attached, which is exactly when a component can be
    // spawned.
    //
    // WHY RequestCreate AND NOT `new Transform3D()` + attach: RequestCreate does
    // three things in one call - spawn, record the class name for reflection, and
    // attach under a parent. A hand-built component would have no type name, and
    // binding would report "field not found on '?'". That was a real bug.
    //
    // NOTE FOR SUBCLASSES: if you override OnReady(), call
    // VisualInstance3D::OnReady() first, or this node will have no transform.
    transformHandle = RequestCreate("Transform3D", "VisualInstance3D component", getHandle());
    if (!transformHandle.valid()) {
        Prime::log("VisualInstance3D", getHandle().describe().c_str(),
            "Failed to create Transform3D component");
    }
}

Transform3D* VisualInstance3D::transform() const {
    // resolve() returns nullptr once the node is gone, so a deleted component is
    // a safe "no transform" rather than a dangling pointer.
    return static_cast<Transform3D*>(handleTable().resolve(transformHandle));
}

Mat4 VisualInstance3D::localMatrix() const {
    // The component's own matrix. Identity when there is no component, so a node
    // without a transform does not move its children.
    if (Transform3D* t = transform()) {
        return t->matrix();
    }
    return Mat4::identity();
}

Mat4 VisualInstance3D::worldMatrix(const Mat4* parentWorld) const {
    // THE ENTIRE COMPOSITION RULE, in one place.
    //
    // This used to be written out in Mesh::draw() and in drawTree(), which meant
    // every node wanting composition had to copy it. Now there is one definition
    // and every visual node inherits the behaviour.
    if (Transform3D* t = transform()) {
        return t->worldMatrix(parentWorld);
    }

    // No component: compose identity, which leaves the ancestor matrix unchanged.
    // That is the correct answer - a node with no transform contributes nothing,
    // so its children sit exactly where the ancestors put them.
    if (parentWorld == nullptr) return Mat4::identity();
    return *parentWorld;
}

void VisualInstance3D::setPosition(const Vec3& p) {
    if (Transform3D* t = transform()) t->position = p;
}

void VisualInstance3D::setRotation(const Vec3& radians) {
    if (Transform3D* t = transform()) t->rotation = radians;
}

void VisualInstance3D::setScale(const Vec3& s) {
    if (Transform3D* t = transform()) t->scaleFactor = s;
}

Vec3 VisualInstance3D::getPosition() const {
    if (Transform3D* t = transform()) return t->position;
    return Vec3(0.0f, 0.0f, 0.0f);
}

Vec3 VisualInstance3D::getRotation() const {
    if (Transform3D* t = transform()) return t->rotation;
    return Vec3(0.0f, 0.0f, 0.0f);
}

Vec3 VisualInstance3D::getScale() const {
    if (Transform3D* t = transform()) return t->scaleFactor;
    return Vec3(1.0f, 1.0f, 1.0f);
}

void VisualInstance3D::drawTree(FrameContext* ctx) {
    // 1. Open the frame. A window acquires a command buffer and begins its
    //    render pass here, clearing colour and depth.
    beginFrame(ctx);

    // 2. Record this node's own draw calls into that pass.
    draw(ctx);

    // 3. Work out what the children should project against. Normally this is
    //    just the incoming context; a window replaces it with its own camera.
    //
    //    Held by value on the stack so the children get a stable address for
    //    the duration of the walk. A window's version is built fresh, so it
    //    cannot dangle.
    FrameContext childCtx = childFrameContext(ctx);

    // ---- COMPOSE THIS NODE'S WORLD MATRIX AND HAND IT DOWN ----
    //
    // `world = parentWorld * local`. That is the entire composition rule: a
    // child's local transform is expressed in its parent's space, so applying
    // the parent's world matrix to it puts the child in world space.
    //
    // ORDER MATTERS AND IS NOT SYMMETRIC: parentWorld * local. Swapping them
    // would rotate the parent about the CHILD's origin, which looks like the
    // whole scene pivoting around each object instead of each object pivoting
    // inside the scene.
    //
    // WHERE `local` COMES FROM: localMatrix(), which each visual node may
    // override. The base returns identity, so a node with no transform of its
    // own contributes nothing and its children are placed exactly as if it were
    // not there - composition is opt-in.
    // worldMatrix() is the single definition of `parentWorld * local`, shared by
    // every visual node. It was previously written out here AND in Mesh::draw(),
    // which is exactly the duplication that caused the two to drift apart.
    Mat4 composed = worldMatrix(ctx->parentWorld);

    // The child context now carries THIS node's world matrix as the children's
    // "parent" matrix. `composed` lives on this stack frame for the duration of
    // the child walk, so the pointer the children receive is stable.
    childCtx.parentWorld = &composed;

    // 4. Walk down. Index loop rather than an iterator: draw() may queue a
    //    child for deletion, and we still want to walk every child this frame.
    //    The removal happens later, in sweep(), where it is safe to erase.
    for (size_t i = 0; i < childCount(); ++i) {
        // The tree is typed as Exposed, but draw() lives on this class. Only
        // nodes that are visual get drawn; a plain Exposed node is skipped and
        // its children are still walked, so a pure-logic node in the middle of
        // the hierarchy does not hide the geometry below it.
        VisualInstance3D* visual =
            dynamic_cast<VisualInstance3D*>(getChildren()[i].get());

        if (visual != nullptr) {
            visual->drawTree(&childCtx);
        }
    }

    // 5. Close the frame. A window ends its render pass, submits the command
    //    buffer, and presents - after every child has recorded its draws.
    endFrame(ctx);
}
