#pragma once

#include "../../Rendering/VisualInstance3D.hpp"

#include <SDL3/SDL.h>

#include "../../../Rendering/ShaderProgram.h"

#include "../../../Core/Math/math.h"

// FileSystem::Path is used in the load() signature, so its header is needed.
#include "../../../Core/OS/FileSystem/filesystem.hpp"

// MeshResource is DATA shared between meshes; Mesh is the NODE that draws it.
// The declaration is needed here because Mesh holds a reference to one.
#include "../../../Core/Resources/MeshResource.hpp"

// Transform3D is a COMPONENT owned by this mesh, not a base class, so its
// declaration is needed here but it is not a parent in the hierarchy.
#include "../Transform3D/Transform3D.hpp"

// Light3D is where the light data comes from. Declared here because Mesh holds
// a pointer to one; the include keeps the type complete so draw() can read it.
#include "../Light3D/Light3D.hpp"

#include <memory>

// ===========================================================================
// A mesh, as a scene node.
// ===========================================================================
//
// WHAT CHANGED, AND WHY
// ---------------------
// This node used to own its geometry: a hardcoded triangle, its own GPU buffer,
// its own upload. That meant two meshes showing the same model parsed it twice
// and uploaded it twice - measured at ~21 ms and ~1 MB of VRAM each time.
//
// Now the geometry lives in a MeshResource, held through the ResourceCache, and
// this node holds a REFERENCE to it. Two meshes loading "Assets/cube.obj" get
// the same resource: one parse, one upload, one buffer in VRAM.
//
//     MeshResource   one per file      - vertices, indices, GPU buffers
//     Mesh           one per instance  - transform, shader, reference
//
// WHY THE SHADER IS STILL PER-MESH, NOT PER-RESOURCE
// -------------------------------------------------
// A pipeline is tied to the vertex format and the render target, not to a
// particular model. Every mesh using the same format and window format could
// share one pipeline - a real optimisation, but it belongs with the renderer
// proper, not here. Keeping it per-mesh is honest for now.
//
// Construction still requires a live GPU device and a claimed window, because
// loading uploads a buffer and builds a pipeline. Create it after the window
// exists - and NEVER at namespace scope, or the GPU calls run before SDL has
// initialised and crash on a null function pointer.
// The bytes pushed to the fragment shader's LightParams.
//
// WHY THIS EXISTS AS A NAMED STRUCT: its layout must match LightParams in
// triangle.slang BYTE FOR BYTE. std140 rules pad a float3 to 16 bytes, so
// `Vec3 position; float power;` would put power at offset 16, not 12. Using
// four floats per member (3 data + 1 spare) makes the padding explicit rather
// than accidental, and a static_assert pins the size so a change here that
// breaks the shader fails at COMPILE time instead of painting the wrong colour.
//
// THE COUPLING IS SILENT IF IT DRIFTS: the pipeline still builds, the light data
// still arrives, and the numbers are simply shifted - a light in the wrong
// place, or a power value used as an ambient floor. No error anywhere.
struct LightBlock {
    float start[4];    // xyz = position, w = power
    float end[4];      // xyz = segment end, w = ambient
    float colour[4];   // rgb = colour,    w = enabled (1.0 or 0.0)
};

// 3 members x 4 floats x 4 bytes. LightParams in the shader is three float4s,
// so the two must agree. Verified at compile time.
static_assert(sizeof(LightBlock) == 48,
              "LightBlock must be three float4s to match LightParams in triangle.slang");

PrimeExposed(Mesh, VisualInstance3D) {
    private:
        // The shared geometry. shared_ptr because the cache holds one reference
        // and every mesh using the model holds another: the resource lives while
        // ANY of them exists, and is released when the last one goes.
        //
        // nullptr means "this mesh has no geometry" - draw() checks and skips.
        std::shared_ptr<Prime::MeshResource> resource;

        // The colour pipeline: shades the surface. Writes depth only when there
        // is NO prepass (otherwise the prepass already filled it).
        ShaderProgram shader;

        // The depth-only pipeline: no colour target, no fragment work worth
        // doing. Used for the prepass. Depth write ON, because filling depth is
        // its entire job.
        //
        // WHY A SEPARATE PIPELINE RATHER THAN A FLAG: depth write, the colour
        // target count and the shaders are all FIXED-FUNCTION STATE baked into a
        // pipeline at creation. There is no "change it at draw time" in SDL_GPU,
        // so two behaviours means two pipelines.
        ShaderProgram depthShader;

        // Animation state. spinSpeed is radians per SECOND, not per frame -
        // update() multiplies it by PRuntimeInfo::deltaTime so the visual speed
        // is identical at 60 Hz and 144 Hz.
        Vec3 spinSpeed = Vec3(0.0f, 0.0f, 0.0f);

        // Whether the frame that draws this mesh has already filled the depth
        // buffer. Set once, before the pipelines are built, because depth-write
        // is baked into a pipeline and cannot change later.
        //
        // Default TRUE: a prepass is the default frame structure, so a mesh
        // created without saying otherwise assumes its depth is already filled.
        bool depthAlreadyWritten = true;

        // The light this mesh shades with. Set by the window each frame, before
        // the colour pass. nullptr means no light is in the scene.
        const Light3D* light = nullptr;


    public:
        // Load a model from a path, through the cache.
        //
        // The path is stored on the resource, so the same file requested by two
        // meshes yields the SAME resource - one parse, one upload.
        explicit Mesh(const Prime::FileSystem::Path& modelPath);

        // Build the depth-only pipeline. Private because it is an implementation
        // detail of construction - callers only ever say whether depth is
        // already written, not how the pipeline is made.
        void createDepthOnlyPipeline();

        // Tell this mesh whether the frame will have already filled depth by the
        // time it draws colour. Must be called BEFORE load(), because the
        // pipelines are built in the constructor and depth-write state is fixed
        // at that point.
        void setDepthAlreadyWritten(bool written);

        // A mesh with no geometry. Exists so the object system can construct a
        // Mesh by name (RequestCreate) - a factory needs a default constructor.
        // A default Mesh draws nothing until load() is called.
        Mesh();

        virtual ~Mesh();

        // Load (or reuse) geometry for a path. Safe to call more than once: a
        // second call for the same path just re-points at the cached resource.
        bool load(const Prime::FileSystem::Path& modelPath);

        // Builds this mesh's component list. Runs once, after the node is in
        // the tree - which is why it is here and not in the constructor.
        //
        // NOTE: the Transform3D component is created by
        // VisualInstance3D::OnReady(), which this MUST call first. It is not
        // created here any more - the base class owns it now, so every visual
        // node has one rather than only meshes.
        virtual void OnReady();

        virtual void update();

        // Records this mesh's draw call into the enclosing frame.
        //
        // `ctx->viewProjection` is the camera's projection * view, supplied by
        // the window that owns this mesh. nullptr means no camera is in play,
        // in which case there is nothing to project against and the mesh draws
        // nothing - a mesh cannot invent a viewpoint.
        virtual void draw(FrameContext* ctx);

        // Whether this mesh has geometry and a pipeline, i.e. whether draw()
        // will do anything.
        //
        // THIS WAS CALLED ready() AND THAT WAS A REAL BUG. Exposed has a
        // non-virtual `void ready()` that runs OnReady() once. A derived class
        // declaring a same-named function HIDES the base one - it does not
        // overload it - so `mesh->ready()` resolved to this bool check and
        // never ran OnReady(). The Transform3D component was therefore never
        // created before main positioned the mesh, setPosition() silently did
        // nothing, every cube stayed at the origin, and the light looked glued
        // to each cube because every mesh computed lighting as if it sat at
        // 0,0,0.
        //
        // The lesson: a derived class must not reuse a base lifecycle name for
        // an accessor. Renamed to hasGeometry().
        bool hasGeometry() const;

        // Which light to shade with this frame. nullptr means "no light", and
        // draw() then pushes a disabled light so the surface is flat ambient
        // rather than reading garbage from an unpushed uniform slot.
        //
        // A raw pointer is safe here: the light lives in the same tree as this
        // mesh, and the window resolves it every frame - so it can never outlive
        // the mesh by more than the frame in progress.
        void setLight(const Light3D* light);


        // The shared geometry, or nullptr when this mesh has none.
        Prime::MeshResource* meshResource() const { return resource.get(); }

        // Radians per second around each axis. (0,1,0) spins around Y.
        //
        // This is Mesh's OWN animation state, not a transform field - it is what
        // update() adds to the transform's rotation each frame.
        void setSpin(const Vec3& radiansPerSecond);
};
