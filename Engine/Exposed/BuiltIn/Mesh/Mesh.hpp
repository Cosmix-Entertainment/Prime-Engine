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
#include <vector>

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
//
// ONE SEGMENT IS DEFINED IN Light3D.hpp, not here.
//
// It lives there because BOTH sides need it: the light tessellates its shape
// into segments, and this file packs them into the GPU block. Mesh.hpp already
// includes Light3D.hpp, so there is no circular include - and one definition
// means the tessellation code and the packing code cannot drift apart.
//
// A light of ANY shape is a list of segments:
//
//     point light    one segment with a == b
//     line light     one segment with a != b
//     bezier curve   N chained segments
//     area light     a grid of segments
//
// So the CPU never tells the shader "this is a curve". It tessellates on the
// CPU and hands over segments. The shader has one piece of maths.
//
// The whole light block: a meta float4 followed by the segment array.
//
// AMBIENT IS IN THE META, NOT PER SEGMENT. With one light it could live in the
// light; with many, summing ambient per light would multiply the floor by the
// light count and wash the scene out. One ambient value per frame is honest.
struct LightBlock {
    // x = number of valid segments, y = ambient floor, zw = unused.
    float meta[4];
    LightSegment segments[kMaxLightSegments];
};

// meta (4 floats) + 32 segments x 3 float4s each.
// 16 + 32*48 = 1552 bytes. Well inside the 64 KB uniform ring.
static_assert(sizeof(LightBlock) == 1552,
              "LightBlock must be meta + 32 LightSegments to match LightParams in triangle.slang");
static_assert(sizeof(LightSegment) == 48,
              "LightSegment must be three float4s to match the shader's LightSegment");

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

        // EVERY light that affects this mesh, set by the window each frame
        // before the colour pass. An empty vector means no light is in the scene,
        // and draw() then pushes a zero-segment block so the surface is flat
        // ambient rather than reading garbage from an unpushed uniform slot.
        //
        // WHY A VECTOR AND NOT ONE POINTER: a scene with two lights must light an
        // object with both. One pointer meant the second light in the tree was
        // simply invisible - not an error, just silently ignored.
        //
        // Raw pointers are safe here: the lights live in the same tree as this
        // mesh, and the window re-collects them every frame - so none can outlive
        // the mesh by more than the frame in progress.
        std::vector<const Light3D*> lights;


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

        // EVERY light that shades this mesh this frame. An empty vector means
        // "no light", and draw() then pushes a zero-segment block so the surface
        // is flat ambient rather than reading garbage from an unpushed slot.
        //
        // WHY A VECTOR AND NOT ONE POINTER: with one pointer the SECOND light in
        // the tree was silently ignored - no error, just a light that did not
        // light anything. A scene needs all of them.
        //
        // Raw pointers are safe here: the lights live in the same tree as this
        // mesh, and the window re-collects them every frame, so none can outlive
        // the mesh by more than the frame in progress.
        void setLights(const std::vector<const Light3D*>& lights);


        // The shared geometry, or nullptr when this mesh has none.
        Prime::MeshResource* meshResource() const { return resource.get(); }

        // Radians per second around each axis. (0,1,0) spins around Y.
        //
        // This is Mesh's OWN animation state, not a transform field - it is what
        // update() adds to the transform's rotation each frame.
        void setSpin(const Vec3& radiansPerSecond);
};
