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
PrimeExposed(Mesh, VisualInstance3D) {
    private:
        // The shared geometry. shared_ptr because the cache holds one reference
        // and every mesh using the model holds another: the resource lives while
        // ANY of them exists, and is released when the last one goes.
        //
        // nullptr means "this mesh has no geometry" - draw() checks and skips.
        std::shared_ptr<Prime::MeshResource> resource;

        ShaderProgram shader;

        // This mesh's Transform3D, as a CHILD component rather than a base class.
        //
        // Held as a Handle rather than a Transform3D* because the child could be
        // detached or deleted while this mesh lives - a raw pointer would
        // dangle. transform() resolves it and returns nullptr when it is gone.
        Handle transformHandle;

        // Animation state. spinSpeed is radians per SECOND, not per frame -
        // update() multiplies it by PRuntimeInfo::deltaTime so the visual speed
        // is identical at 60 Hz and 144 Hz.
        Vec3 spinSpeed = Vec3(0.0f, 0.0f, 0.0f);

    public:
        // Load a model from a path, through the cache.
        //
        // The path is stored on the resource, so the same file requested by two
        // meshes yields the SAME resource - one parse, one upload.
        explicit Mesh(const Prime::FileSystem::Path& modelPath);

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
        virtual void OnReady();

        virtual void update();

        // Records this mesh's draw call into the enclosing frame.
        //
        // `ctx->viewProjection` is the camera's projection * view, supplied by
        // the window that owns this mesh. nullptr means no camera is in play,
        // in which case there is nothing to project against and the mesh draws
        // nothing - a mesh cannot invent a viewpoint.
        virtual void draw(FrameContext* ctx);

        bool ready() const;

        // The shared geometry, or nullptr when this mesh has none.
        Prime::MeshResource* meshResource() const { return resource.get(); }

        // The transform component. nullptr when this mesh has no transform
        // attached (or it was detached), in which case draw() uses identity.
        Transform3D* transform() const;

        // Convenience: write through to the transform component's position.
        // No-op when there is no transform.
        void setPosition(const Vec3& p);
        void setRotation(const Vec3& radians);
        void setScale(const Vec3& s);

        // Radians per second around each axis. (0,1,0) spins around Y.
        void setSpin(const Vec3& radiansPerSecond);
        Vec3 getRotation() const;
        Vec3 getPosition() const;
};
