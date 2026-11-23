#pragma once

#include "../../Core/Runtime/runtime.hpp"

// math.h is needed for real now: localMatrix() and worldMatrix() RETURN a Mat4,
// so the type must be complete here. The header previously avoided this by
// holding only a pointer, which was worth doing - but a return type cannot be
// forward-declared. This is the honest cost of putting the transform matrix on
// the base class, and it buys every visual node composition for free.
#include "../../Core/Math/math.h"

// FrameContext holds a POINTER to a Frustum, so the definition is not needed -
// the .cpp that dereferences it includes Frustum.hpp.
struct Frustum;

// The GPU seam's Pass, forward-declared. A pointer is all this header needs, so
// it pulls in no backend type.
namespace Prime::GPU { class Pass; }

// Transform3D is the component this class owns. Only the Handle type and a
// pointer are used here, so a forward declaration is enough for the header; the
// .cpp includes the real definition to call matrix().
class Transform3D;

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

    // The six planes of the visible volume, derived from viewProjection.
    // nullptr when no camera is in play - in which case nothing is culled,
    // because "no camera" must not mean "nothing is visible".
    //
    // WHY THE FRUSTUM TRAVELS WITH THE CONTEXT: culling needs the same matrix
    // the GPU uses. Building it per mesh would repeat the extraction once per
    // object per frame; building it once when the window hands down the context
    // costs one extraction per frame per window.
    const Frustum* frustum = nullptr;

    // The frame being recorded. A window acquires the command buffer and opens
    // the render pass in beginFrame(); every descendant records its draws into
    // that same pass, then the window submits in endFrame().
    //
    // Both are null outside a window's frame, which is why a mesh checks them.
    SDL_GPUCommandBuffer* commandBuffer = nullptr;
    SDL_GPURenderPass* renderPass = nullptr;

    // ---- THE SEAM'S PASS ----
    //
    // The backend-neutral drawing context. Everything a draw needs - pipeline,
    // buffers, uniforms, the draw call itself - goes through this, so a node
    // never learns which backend is recording.
    //
    // It travels alongside commandBuffer/renderPass rather than replacing them
    // for now: the window still uses the raw SDL handles for the debug readback
    // passes and the prepass hand-over. Once those are converted too, the raw
    // handles can go, and this becomes the only drawing context.
    //
    // Forward-declared (it is a pointer) so this header needs no GPU include.
    Prime::GPU::Pass* gpuPass = nullptr;

    // ---- PARENT->CHILD TRANSFORM COMPOSITION ----
    //
    // The accumulated WORLD matrix of everything ABOVE the node being drawn.
    // A node's own world matrix is `parentWorld * local`, and this is the
    // `parentWorld` half.
    //
    // WHY IT TRAVELS IN THE CONTEXT AND NOT IN Transform3D::update():
    //
    //   1. A Transform3D does not know its own parent's world matrix. Its parent
    //      is the node that OWNS it (a Mesh), and that node's parent is whatever
    //      contains the Mesh. The Transform sees none of that chain.
    //
    //   2. tick() walks TOP-DOWN, parent before child. So when a Transform's
    //      update() runs, its parent's world matrix has not been computed yet
    //      this frame - it would use LAST FRAME's value, giving every transform
    //      a one-frame lag. The whole point of composition is that a child
    //      follows its parent in the SAME frame.
    //
    //   3. draw() also walks top-down, AND it is where the matrix is actually
    //      needed. Carrying the accumulator here means one matrix per node per
    //      frame, computed exactly when it is used.
    //
    // nullptr means "no ancestor transform", which is the same as identity - the
    // root passes nullptr and a top-level node behaves exactly as it did before
    // composition existed.
    const Mat4* parentWorld = nullptr;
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

        // ---- TRANSFORM ----
        //
        // EVERY visual node owns a Transform3D, as a CHILD component. That is
        // what makes composition universal instead of per-class.
        //
        // WHY THE BASE CLASS OWNS IT: it used to live only on Mesh, which meant
        // a Light3D had a bare `position` field and no way to be moved by
        // anything, and the matrix-building code was a static helper inside
        // Mesh.cpp. Moving the component here means every drawable - mesh, light,
        // camera, window, a future group node - gets composition without writing
        // any code of its own.
        //
        // WHY A HANDLE AND NOT A MEMBER: the component is a real node in the
        // tree, so it can be detached or deleted while this node lives. A raw
        // pointer would dangle; a Handle resolves to nullptr when the node is
        // gone, which transform() turns into a safe "no transform".
        //
        // WHY CREATED LAZILY IN OnReady: during a constructor the object is not
        // fully built and has no parent, so RequestCreate cannot attach anything
        // to it yet.
        Handle transformHandle;

        // Creates this node's Transform3D component. Runs once, after the node
        // is complete and attached - the earliest point at which a child can be
        // spawned. Subclasses that override this MUST call it first.
        virtual void OnReady();

        // The Transform3D component, or nullptr when this node has none.
        Transform3D* transform() const;

        // This node's own LOCAL matrix - its transform relative to its parent.
        //
        // Built from the Transform3D component when there is one, and identity
        // when there is not. Identity is the honest answer: a node with no
        // transform does not move its children.
        //
        // Still virtual, because a subclass may want a matrix that is NOT a
        // plain translate/rotate/scale - an animated node, or one whose transform
        // is derived from something else.
        virtual Mat4 localMatrix() const;

        // This node's WORLD matrix: its local matrix composed with every
        // ancestor's.
        //
        // `world = parentWorld * local`. That is the entire composition rule, and
        // it is the same multiply for every node in the engine - which is why it
        // lives here once instead of in each drawable.
        //
        // parentWorld == nullptr means "no ancestor" and is identical to identity,
        // so a top-level node behaves exactly as before composition existed.
        Mat4 worldMatrix(const Mat4* parentWorld) const;

        // Convenience writers that go through the component. No-ops when there is
        // no transform, which is honest: asking an untransformed node to move is
        // not an error, it is a request the node cannot fulfil.
        void setPosition(const Vec3& p);
        void setRotation(const Vec3& radians);
        void setScale(const Vec3& s);
        Vec3 getPosition() const;
        Vec3 getRotation() const;
        Vec3 getScale() const;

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
