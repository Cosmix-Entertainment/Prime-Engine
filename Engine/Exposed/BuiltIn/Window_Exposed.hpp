
#pragma once


#include "../Rendering/VisualInstance3D.hpp"

#include "../../Platform/SDL/platform.h"

#include "../../Core/Math/math.h"

#include "../../Rendering/ShaderProgram.h"

// A Frustum is held BY VALUE in this class, so the full definition is required
// here - a forward declaration would leave the member's size unknown.
#include "../../Core/Math/Frustum.hpp"

// Light3D appears in a helper signature below, so the type must be complete.
#include "Light3D/Light3D.hpp"

#include <cstdint>
#include <vector>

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

        // The visible volume for this frame, rebuilt whenever the context is
        // handed down. A member rather than a local because the FrameContext
        // holds a pointer to it and must outlive childFrameContext().
        Frustum frustum;

        // The pipeline that draws a light's GIZMO - the visible marker showing
        // where the light is. Built once, lazily, on the first frame.
        //
        // WHY ON THE WINDOW AND NOT ON THE LIGHT: a light does not draw itself.
        // The window owns the render pass and already resolves the light each
        // frame, so it is the one place that knows both "there is a light" and
        // "here is an open pass". Putting the draw on Light3D would mean every
        // light holding a pipeline it might never use, and a light needing a
        // render pass it has no business knowing about.
        ShaderProgram gizmoShader;
        bool gizmoShaderTried = false;

        // Whether to draw light gizmos at all. On by default: a light you cannot
        // see is a light you cannot place.
        bool gizmosEnabled = true;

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

        // Whether this window renders a depth prepass. A mesh reads this when
        // building its pipelines, because the colour pipeline's depth-write
        // state depends on it: with a prepass the depth buffer is already
        // filled, so the colour pass must not write it again.
        bool depthPrepassEnabled() const;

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

        // Turn the light gizmo on or off. Exposed so a scene can hide markers
        // (a game would), and so the A/B test can prove they draw anything.
        void setGizmosEnabled(bool on) { gizmosEnabled = on; }
        bool gizmosAreEnabled() const { return gizmosEnabled; }

        // DEBUG: count pixels in the FULL frame, including things drawn after the
        // children - i.e. the light gizmo. The other readback helpers render a
        // single node in isolation, so they cannot see the gizmo at all; this one
        // runs the whole window draw so the count reflects what is really on
        // screen.
        //
        // Returns -1 on failure. `distinctBrightness` (optional) is filled with
        // how many different green values appear, which proves the gizmo's flat
        // colour added new values.
        int debugCountFramePixels(bool drawGizmo, int* distinctBrightness = nullptr);

        // DEBUG: render ONE node in isolation and return the mean brightness of
        // the pixels it covers. Returns -1 on failure.
        //
        // WHY THIS EXISTS: it is the direct test of "is the light in world
        // space?". Two meshes at different world positions, lit by ONE light,
        // must have DIFFERENT mean brightness, because inverse-square falloff
        // depends on distance. If both report the same mean, the shader is
        // measuring distance in MODEL space - so each mesh thinks it sits at the
        // origin and gets its own private copy of the light. That was a real bug
        // and this is the probe that catches it.
        float debugMeanBrightnessOf(Exposed* node);

        // DEBUG: where on SCREEN does this node appear? Renders it alone and
        // returns the bounding box of the pixels it covers, in normalised screen
        // coordinates (-1..1, x right, y up). Returns false if it covers nothing.
        //
        // WHY THIS IS THE RIGHT MEASUREMENT: pixel COUNTS cannot tell you
        // whether two objects look like "one stationary, one orbiting" or "two
        // side by side". Their POSITIONS on screen can. This is the direct
        // answer to "does it look right?", measured rather than guessed.
        bool debugScreenBoundsOf(Exposed* node, float& minX, float& maxX,
                                 float& minY, float& maxY);

    private:
        // Walk a subtree and tell every Mesh which pass it is in.
        //
        // Why on the window: only the window knows the frame structure, and it
        // is the one thing that walks the tree twice. Pushing the fact DOWN the
        // tree from here keeps meshes ignorant of the frame layout - a mesh just
        // answers "am I in the prepass?".
        void setDepthAlreadyWrittenIn(Exposed* node, bool written);

        // Collect EVERY Light3D in this window's subtree, then tell every mesh
        // about all of them. Called once per frame, BEFORE the colour walk.
        //
        // WHY THE WINDOW DOES THIS AND NOT THE MESH: a mesh must not go hunting
        // up and down the tree for lights - that would be a search per mesh per
        // frame, and it would make the mesh depend on the tree shape. The window
        // already walks the tree, so it collects the lights once and pushes the
        // list down.
        //
        // WHY A VECTOR: the old version returned the FIRST light and stopped.
        // A scene with two lights was lit by only one of them, silently - the
        // second was not broken, it was invisible, which is worse because there
        // is nothing to see in a log.
        void collectLights(Exposed* node, std::vector<const Light3D*>& out);
        void applyLightsToSubtree(Exposed* node,
                                  const std::vector<const Light3D*>& lights);

        // Draw EVERY light's gizmo into the colour pass. Called once per frame,
        // AFTER every child has drawn, so the markers sit on top rather than
        // being hidden behind the geometry they light.
        void drawLightGizmo(FrameContext* ctx, const Light3D* light);

        // Build the gizmo pipeline on first use.
        bool ensureGizmoPipeline();

        // Render offscreen through the DAWN backend and read the pixels back.
        //
        // WHY ONE HELPER AND NOT A COPY PER PROBE: every probe below needs
        // pixels, and each would otherwise carry its own ~60-line copy of the
        // same setup. Five copies of the same thing is exactly the duplication
        // that lets two copies drift apart - and a probe that measures the wrong
        // thing is worse than no probe at all.
        //
        // `node` renders that node alone; nullptr renders the whole subtree.
        // Returns false when the render or the readback failed.
        //
        // The pixels come back as tightly packed RGBA/BGRA bytes, width*height*4.
        // The pass clears to (0,0,0), so BLACK IS THE BACKGROUND here - unlike
        // the SDL path, whose clear colour is the window's own.
        bool renderOffscreenDawn(Exposed* node, bool drawGizmo,
                                 std::vector<uint8_t>& pixels);
};


