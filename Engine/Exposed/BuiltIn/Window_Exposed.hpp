
#pragma once


#include "../Rendering/VisualInstance3D.hpp"

#include "../../Platform/SDL/platform.h"

#include "../../Core/Math/math.h"

// The resize event, declared here so every module that includes this header
// shares the same EventType object - and therefore the same registry id.
// Open registration means the engine has no central list of event types.
extern const EventType kWindowResized;

// Payload carried by kWindowResized. Handlers cast event.payload to this.
struct WindowResizedPayload {
    int width;
    int height;
};

// A window is a visual node: it is the thing that owns a GL context and hands
// a camera matrix to whatever it contains. That is why it derives from
// VisualInstance3D rather than Exposed - it has a draw() phase, and the tree
// walk needs to find it.
PrimeExposed(TLWindow, VisualInstance3D) {
    
    const char* name;
    private:
        Window *newWin;

        // The camera this window renders through. A raw pointer, not owned:
        // the camera is a sibling in the tree, owned by the root. Null means
        // "no camera", in which case children are handed nullptr and any of
        // them that need a projection will draw nothing.
        class Camera* camera = nullptr;

        // Last size reported to listeners. The window emits WindowResized only
        // when this actually changes, so a stationary window costs nothing.
        // Zero initially so the first frame always emits once, giving listeners
        // a correct starting aspect ratio.
        int lastWidth = 0;
        int lastHeight = 0;

    public:
        TLWindow();
        ~TLWindow();
        virtual void update();

        // Opens the frame: acquires a command buffer, begins the render pass,
        // clears colour and depth. This is the only node in a normal tree that
        // does this - everything below it just records into the pass.
        virtual void beginFrame(FrameContext* ctx);

        // A window does not draw itself. It hosts children, which draw into
        // the pass it opened in beginFrame().
        virtual void draw(FrameContext* ctx);

        // Hands this window's own camera to its children. Overrides the base
        // default (which passes the incoming context through) because a window
        // is where the viewpoint comes from.
        virtual FrameContext childFrameContext(FrameContext* incoming);

        // Closes the frame: ends the render pass, submits the command buffer,
        // presents the swapchain. Runs AFTER all children have drawn - this is
        // the hook that exists specifically so submitting cannot happen too
        // early.
        virtual void endFrame(FrameContext* ctx);

        // The underlying platform window. Needed by anything that wants to
        // make this window's GL context current - which is now a real
        // requirement, since a window is what draws its children.
        Window* window() const;

        // Which camera to render through. Passing nullptr means children are
        // handed nullptr, i.e. nothing that needs a projection will draw.
        void setCamera(class Camera* cam);
        class Camera* getCamera() const;

        // DEBUG: render one frame into an offscreen texture and count pixels
        // that are not the clear colour. Returns -1 on failure.
        //
        // Why this lives on the window and not in the platform layer: it needs
        // to walk the tree, and the platform layer must stay ignorant of
        // Exposed. A window already owns that walk, so it is the right home.
        int debugCountDrawnPixels();

        // DEBUG: count how many DISTINCT bright values the drawn pixels have.
        //
        // WHY THIS PROVES SHADING: if normals are not reaching the fragment
        // shader, every fragment computes the same dot product and the whole
        // cube is one flat colour - distinct values = 1. A faceted cube lit by
        // one directional light shows a different brightness per face, so a
        // working normal attribute gives several distinct values. Returns -1 on
        // failure.
        int debugCountDistinctBrightness();
};


