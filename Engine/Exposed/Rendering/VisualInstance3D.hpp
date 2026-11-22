#pragma once

#include "../../Core/Runtime/runtime.hpp"

// Anything that can put pixels on a screen.
//
// ---------------------------------------------------------------------------
// Why this is a separate base class rather than a method on Exposed
// ---------------------------------------------------------------------------
// Exposed is the object system - identity, ownership, ticking, events. It has
// no business knowing what a camera matrix is. Splitting draw() out here means
// Runtime.hpp contains no rendering concepts at all: no Mat4, no math.h, no GPU.
// A node that only simulates (a timer, a state machine) inherits Exposed and is
// never asked to draw.
//
// ---------------------------------------------------------------------------
// Why this file is shaped around a COMMAND BUFFER
// ---------------------------------------------------------------------------
// The old design assumed immediate-mode GL: a window made its context current,
// cleared, children drew one call at a time, the window swapped. That is why it
// needed three hooks (draw / childViewProjection / afterDraw) - ordering had to
// be expressed by the base class because presenting too early silently produced
// an empty frame.
//
// SDL3 GPU works differently. You acquire ONE command buffer, record the whole
// frame into it (begin pass, draw everything, end pass), then submit it once.
// The frame is a scope, not a sequence of independent calls.
//
// So the hooks are renamed and re-scoped to match:
//
//     beginFrame(ctx)   acquire a command buffer, open a render pass
//     draw(ctx)         record this node's draw calls INTO that pass
//     endFrame(ctx)     close the pass, submit the buffer, present
//
// The nesting is the same as before (window -> children -> present last), but
// now it matches the API rather than fighting it. Crucially, draw() for every
// node in a window's subtree happens while the SAME pass is open, which is
// exactly what a command buffer wants.
//
// ---------------------------------------------------------------------------
// What a "FrameContext" is
// ---------------------------------------------------------------------------
// The thing passed down the tree. Today it carries the camera matrix. On the
// SDL3 GPU path it will also carry the command buffer and the open render pass,
// because a mesh cannot draw without them. Keeping it a struct (rather than
// adding more parameters to every hook) means adding a field later is not a
// signature change for every subclass.
//
// Mat4 is only forward-declared: this header never needs its layout, only a
// pointer to it. The .cpp includes math.h for the one place that genuinely
// needs a matrix.

struct Mat4;

// Forward declarations rather than including SDL: this header is included by
// every node in the tree, and dragging SDL into all of them would be noise.
// A pointer only needs the name to exist.
struct SDL_GPUCommandBuffer;
struct SDL_GPURenderPass;

// Everything a node needs to record a frame. Passed by pointer so nullptr can
// mean "no camera / not recording" without inventing a fake matrix.
//
// Why a struct rather than more parameters: adding a field is not a signature
// change for every subclass. That is exactly what happened here - the GPU
// handles were added without touching draw()'s shape.
struct FrameContext {
    // Camera projection * view, or nullptr when no camera is in play.
    const Mat4* viewProjection = nullptr;

    // The frame being recorded. A window acquires the command buffer and opens
    // the render pass in beginFrame(); every descendant records its draws into
    // that same pass, then the window submits in endFrame().
    //
    // Both are null outside a window's frame, which is why a mesh checks them.
    SDL_GPUCommandBuffer* commandBuffer = nullptr;
    SDL_GPURenderPass* renderPass = nullptr;
};

// Registers VisualInstance3D itself, quietly. It is infrastructure: you would
// never RequestCreate("VisualInstance3D"), so it does not deserve a log line
// every startup. Using PrimeExposedQuiet keeps the class system uniform - every
// engine class goes through the same macro - without cluttering the log.
//
// Note this does make VI3D factory-constructible. That is harmless (it is a
// valid Exposed with a working default draw()), but if you ever want to forbid
// it, the fix is a protected constructor rather than dropping registration.
// Back to inheriting Exposed directly.
//
// It briefly inherited Transform3D, so every drawable WAS a transform. That was
// wrong: a Transform3D is a COMPONENT, not a kind of drawable. A mesh is not a
// position - it HAS one. Inheriting it meant "mesh is-a transform", which made
// it impossible to give a mesh a transform that is a sibling component, and
// impossible to compose a parent's transform with a child's.
//
// Now a drawable owns its Transform3D as a CHILD (see Mesh::OnReady), and
// reaches it through a Handle.
PrimeExposedQuiet(VisualInstance3D, Exposed) {
    public:
        VisualInstance3D();
        virtual ~VisualInstance3D();

        // Open the frame. Called once, by the outermost visual node (a window).
        //
        // A window acquires a command buffer here and begins its render pass,
        // clearing colour and depth. Default does nothing, so a node that is
        // not a frame owner can still be drawn by its parent.
        virtual void beginFrame(FrameContext* ctx);

        // Record this node's draw calls. Called BEFORE this node's children
        // are walked.
        //
        // On the SDL3 GPU path this records into ctx->renderPass, which the
        // enclosing window opened in beginFrame(). Default does nothing.
        virtual void draw(FrameContext* ctx);

        // What context to hand to this node's children.
        //
        // Default returns whatever came in - most nodes pass the camera
        // straight through. A window overrides this to supply ITS OWN camera
        // matrix, because a window is the thing that knows the viewpoint for
        // everything inside it. That is how the root can pass nullptr and a
        // window can still give its subtree a real projection.
        virtual FrameContext childFrameContext(FrameContext* incoming);

        // Close the frame. Called AFTER every descendant has drawn.
        //
        // A window ends its render pass, submits the command buffer, and
        // presents the swapchain here. This MUST be last - submitting before
        // the children have recorded their draws hands the compositor an empty
        // frame. That is the exact bug that made the triangle invisible under
        // the old GL path, and the reason this is a separate hook rather than
        // the tail of draw().
        virtual void endFrame(FrameContext* ctx);

        // Walk this subtree: beginFrame, draw, children, endFrame.
        // Non-virtual on purpose, same reason tick() is non-virtual: a subclass
        // overriding draw() cannot accidentally stop its children from drawing.
        //
        // The dynamic_cast is why draw() lives on a separate base at all. The
        // tree is typed as Exposed, but draw() lives here - so each node is
        // checked once per frame on the way down. The cost is a pointer compare
        // against the class's type info; it is the price of keeping Exposed
        // free of rendering.
        void drawTree(FrameContext* ctx);
};
