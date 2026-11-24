#pragma once

#include "../Math/math.h"
#include "../OS/FileSystem/filesystem.hpp"
#include "MeshData.hpp"
#include "ResourceStore.hpp"
#include "Resources/MaterialResource/MaterialResource.hpp"
#include "Resources/BezierCurve3D/BezierCurve3D.hpp"

// The GPU seam. This header used to include SDL3/SDL.h for SDL_GPUBuffer; now
// it names only Prime::GPU types, so it compiles against any backend.
#include "Rendering/GPU/GPU.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>

// ===========================================================================
// Engine/Core/Resources/MeshResource.hpp - shared mesh data + its GPU buffer
// ===========================================================================
//
// THE PROBLEM THIS SOLVES
// -----------------------
// Today a Mesh node owns its geometry outright: it parses vertices, creates a
// GPU buffer, and uploads. Two Mesh nodes using the same model therefore parse
// it twice and upload it twice. Measured on a 10k-triangle grid:
//
//     parse once     21.94 ms      972 KB CPU
//     parse again    20.35 ms      another 972 KB CPU
//     + GPU upload   a second full copy in VRAM
//
// VRAM is the scarcer resource, and it is the one nobody notices they are
// wasting until a scene has hundreds of objects.
//
// A MeshResource is the fix: ONE object per file, holding both the CPU data and
// the GPU buffer. Every Mesh that uses that file holds a reference to the SAME
// resource, so there is one parse and one upload no matter how many meshes
// exist.
//
//     MeshResource  (one per file)
//       ├─ MeshData           CPU vertices - kept for LOD generation later
//       ├─ SDL_GPUBuffer      GPU copy, uploaded once
//       ├─ Path               identity: which file this came from
//       └─ refcount           via shared_ptr, not stored here
//
//     MeshInstance  (many)
//       └─ shared_ptr<MeshResource>   points at the shared resource
//
// WHY THE GPU BUFFER LIVES HERE AND NOT IN Mesh
// ---------------------------------------------
// If Mesh owned the buffer, two meshes sharing a resource would still need two
// buffers, and the sharing would be pointless. The buffer has to live with the
// data it was uploaded from.
//
// WHY THE CPU DATA IS KEPT AFTER UPLOAD
// -------------------------------------
// It would be tempting to free MeshData once the GPU has a copy - that would
// halve CPU memory. But VirtualMeshStreaming needs the CPU data to generate
// LODs, and a lost GPU device needs it to re-upload. Keeping it is the
// decision that avoids a refactor later.

namespace Prime {

    class MeshResource {
        public:
            // WHAT A RESOURCE KNOWS
            // ---------------------
            // The geometry (CPU), the GPU buffer, and where it came from.
            // It knows NOTHING about nodes, transforms, or the scene tree -
            // a resource is data, not a thing in the world.

            MeshResource() = default;
            ~MeshResource();

            // Resources are not copyable: the GPU buffer is an owned handle, and
            // two MeshResource objects sharing one SDL_GPUBuffer would both try
            // to release it. Sharing is done by reference (shared_ptr), not by
            // copying.
            MeshResource(const MeshResource&) = delete;
            MeshResource& operator=(const MeshResource&) = delete;

            // Fill the resource from parsed geometry and upload it to the GPU.
            //
            // Returns false when there is nothing to upload, or when the GPU
            // refuses the buffer. On failure the resource is left empty and
            // ready() returns false.
            // Upload through the GPU seam. The seam's Device is opaque, so this
            // header names no backend type - which is the whole point: a header
            // that says SDL_GPUBuffer cannot compile against Dawn.
            bool upload(GPU::Device* device, MeshData&& data, const FileSystem::Path& sourcePath);

            // True when this resource holds geometry and a live GPU buffer.
            bool ready() const { return gpuBuffer != nullptr && !data.empty(); }

            // The GPU vertex buffer. nullptr when not uploaded.
            GPU::Buffer* buffer() const { return gpuBuffer; }

            // The GPU index buffer. nullptr when not uploaded.
            //
            // WHY A SEPARATE INDEX BUFFER: vertices alone cannot express shared
            // corners. A cube has 8 corners but 12 triangles; without indices
            // you would store 36 vertices instead of 8. Indices let the GPU
            // reuse them - less VRAM and better cache behaviour.
            GPU::Buffer* indexBuffer() const { return gpuIndexBuffer; }

            // How many indices to draw. 0 when not uploaded.
            uint32_t indexCount() const { return (uint32_t)data.indices.size(); }

            // How many vertices. Needed for the draw call.
            uint32_t vertexCount() const { return (uint32_t)data.vertices.size(); }

            // The CPU-side geometry. Kept for LOD generation and re-upload.
            const MeshData& meshData() const { return data; }

            // Which file this came from. Identity for the cache.
            const FileSystem::Path& path() const { return sourcePath; }

            // ---- BOUNDING SPHERE, for culling ----
            //
            // WHY A SPHERE AND NOT A BOX: a sphere is ONE centre and ONE radius,
            // so a visibility test is a single distance comparison. A box would
            // need six planes or eight corners, and the sphere is never
            // SMALLER than the geometry, so a sphere test can only ever cull
            // something that is genuinely off-screen. The cost is false
            // positives near the screen edge (a sphere poking into view when the
            // geometry does not), which is the safe direction to be wrong.
            //
            // WHY IT IS COMPUTED AT UPLOAD AND NOT PER FRAME: it depends only on
            // the vertices, which never change after loading. Computing it once
            // here costs one pass over the data; computing it per frame would
            // cost that same pass every frame for no reason.
            //
            // WHY MODEL SPACE: this is the geometry's own extent, unrotated and
            // unscaled. The caller applies the instance's transform when testing.
            // A sphere is rotation-invariant, so only translation and the largest
            // scale factor matter - which is why a radius alone is enough.
            const Vec3& boundsCentre() const { return boundCentre; }
            float boundsRadius() const { return boundRadius; }

        private:
            MeshData data;
            GPU::Buffer* gpuBuffer = nullptr;
            GPU::Buffer* gpuIndexBuffer = nullptr;
            FileSystem::Path sourcePath;

            // The device this resource's buffers belong to.
            //
            // WHY IT IS REMEMBERED: destroying a buffer needs the device as its
            // first argument, so the destructor cannot release the buffers
            // without it. A resource cannot outlive its device in practice, but
            // storing the pointer makes the destructor self-contained instead of
            // depending on a global.
            GPU::Device* releaseDevice = nullptr;

            // The geometry's bounding sphere in MODEL space, computed once at
            // upload. See boundsCentre()/boundsRadius() above for why a sphere.
            Vec3  boundCentre = Vec3(0.0f, 0.0f, 0.0f);
            float boundRadius = 0.0f;
    };

    // -----------------------------------------------------------------------
    // The cache
    // -----------------------------------------------------------------------
    //
    // One global cache, reached through resourceCache(). Same pattern as
    // handleTable() and bindingRegistry(): a function-local static, so it is
    // constructed on first use and there is no initialisation-order problem.
    //
    // WHY A GLOBAL AND NOT SOMETHING OWNED BY THE ENGINE: every node that wants
    // a resource needs to reach the cache, and threading a pointer through every
    // constructor would be noise. A global also means the cache outlives any
    // particular scene - which is what a resource cache should do.
    //
    // WHY IT NOW HOLDS STORES RATHER THAN ONE MAP
    // -------------------------------------------
    // It used to hold one map typed for meshes:
    //
    //     std::unordered_map<std::string, std::shared_ptr<MeshResource>>
    //
    // so every new resource type (material, font, curve) meant editing this
    // class. That is backwards - the cache is a POLICY (load once, share by
    // path, release when unused), and what it stores should not require
    // touching it.
    //
    // Each type now gets its own ResourceStore<T>. Adding a type is one member
    // and one accessor here; the policy lives in the template and never changes.
    // "Infinite amounts" is therefore structural, not a promise: there is no
    // list of known types anywhere, just a store per type that is asked for.
    class ResourceCache {
        public:
            // Get a mesh resource for a path, loading and uploading it on first
            // request. Every later request for the SAME path returns the SAME
            // object.
            //
            // Returns nullptr when the file cannot be parsed or the GPU refuses
            // the upload. A nullptr is a normal answer - a missing asset is not
            // a crash.
            //
            // WHY THE PATH IS NORMALISED FIRST: "assets/./crate.obj" and
            // "assets/crate.obj" name the same file, so they must hit the same
            // entry. Without normalising, the same model would be loaded twice.
            std::shared_ptr<MeshResource> getMesh(GPU::Device* device,
                                                  const FileSystem::Path& path);

            // How many resources are currently held, across every type. For
            // diagnostics.
            size_t size() const {
                return meshes.size() + materials.size() + curves.size();
            }

            // Drop every cached resource. Used on shutdown so GPU buffers are
            // released while the device is still alive - releasing after
            // SDL_DestroyGPUDevice is a use-after-free.
            void clear();

            // ---- THE TYPED STORES ----
            //
            // Public so a caller can reach a store directly and pass its own
            // loader (see ResourceStore::get). Keeping them public rather than
            // writing one accessor method per type is what makes a new type
            // cost one line instead of a method.
            ResourceStore<MeshResource>  meshes;
            ResourceStore<MaterialResource> materials;
            ResourceStore<BezierCurve3D> curves;
    };

    // The one global cache.
    ResourceCache& resourceCache();

}
