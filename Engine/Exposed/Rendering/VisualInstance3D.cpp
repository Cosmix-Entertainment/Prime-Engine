#include "VisualInstance3D.hpp"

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
