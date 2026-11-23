#include "MeshResource.hpp"

#include "Loaders/ObjLoader.hpp"

#include "../Log/Engine.hpp"

#include <cstring>
#include <cmath>

namespace Prime {

    MeshResource::~MeshResource() {
        // GPU objects are not garbage collected: every handle must be released.
        //
        // ORDER MATTERS AT SHUTDOWN. These buffers must be released while the
        // device is still alive, so shutdown is: resourceCache().clear() FIRST,
        // then destroyDevice. Releasing after the device is gone is a
        // use-after-free.
        //
        // THROUGH THE SEAM: one call per buffer, and the seam forwards to
        // whatever backend is live. No SDL_ReleaseGPUBuffer here any more, which
        // is what lets this file compile against Dawn.
        if (releaseDevice != nullptr) {
            if (gpuIndexBuffer != nullptr) {
                GPU::destroyBuffer(releaseDevice, gpuIndexBuffer);
                gpuIndexBuffer = nullptr;
            }
            if (gpuBuffer != nullptr) {
                GPU::destroyBuffer(releaseDevice, gpuBuffer);
                gpuBuffer = nullptr;
            }
        }
    }

    bool MeshResource::upload(GPU::Device* device, MeshData&& newData,
                              const FileSystem::Path& sourcePathIn) {
        if (device == nullptr) return false;
        if (newData.empty())  return false;

        data = std::move(newData);
        sourcePath = sourcePathIn;
        releaseDevice = device;

        // ---- COMPUTE THE BOUNDING SPHERE, ONCE ----
        //
        // The centre is the midpoint of the axis-aligned box around the
        // vertices, and the radius is the distance from that centre to the
        // FARTHEST vertex. Using the AABB centre rather than the average vertex
        // position matters: an average would be pulled toward wherever the
        // triangles are dense, giving a tighter-but-wrong sphere that could clip
        // real geometry.
        {
            Vec3 lo = data.vertices[0].position;
            Vec3 hi = lo;
            for (const Vertex& v : data.vertices) {
                if (v.position.x < lo.x) lo.x = v.position.x;
                if (v.position.y < lo.y) lo.y = v.position.y;
                if (v.position.z < lo.z) lo.z = v.position.z;
                if (v.position.x > hi.x) hi.x = v.position.x;
                if (v.position.y > hi.y) hi.y = v.position.y;
                if (v.position.z > hi.z) hi.z = v.position.z;
            }
            boundCentre = (lo + hi) * 0.5f;

            float maxSq = 0.0f;
            for (const Vertex& v : data.vertices) {
                float dSq = (v.position - boundCentre).dot(v.position - boundCentre);
                if (dSq > maxSq) maxSq = dSq;
            }
            boundRadius = std::sqrt(maxSq);
        }

        // STEP 1: create the GPU vertex buffer, through the seam.
        //
        // WHAT USED TO BE HERE: roughly 120 lines of SDL_GPU dance - create the
        // buffer, create a transfer buffer, map it, memcpy, unmap, acquire a
        // command buffer, begin a copy pass, upload, end the pass, submit,
        // release the transfer buffer... TWICE, once for vertices and once for
        // indices.
        //
        // WHAT IS HERE NOW: two calls. The staging dance still happens, inside
        // the SDL backend, because SDL_GPU genuinely requires it. Dawn does not -
        // it has queue.writeBuffer - and that backend will simply not do it.
        // The seam's signature takes plain bytes and says nothing about staging,
        // which is exactly what lets the two backends differ.
        gpuBuffer = GPU::createBuffer(device, GPU::BufferUsage::Vertex,
                                      data.vertices.data(),
                                      (uint32_t)(data.vertices.size() * sizeof(Vertex)));
        if (gpuBuffer == nullptr) {
            Prime::log("MeshResource", sourcePath.str().c_str(),
                "Vertex Buffer Failed");
            return false;
        }

        // STEP 2: the index buffer. Same call, different usage.
        //
        // WHY A SEPARATE INDEX BUFFER: vertices alone cannot express shared
        // corners. A cube has 8 corners but 12 triangles; without indices you
        // would store 36 vertices instead of 8. Indices let the GPU reuse them -
        // less VRAM and better cache behaviour.
        gpuIndexBuffer = GPU::createBuffer(device, GPU::BufferUsage::Index,
                                           data.indices.data(),
                                           (uint32_t)(data.indices.size() * sizeof(uint32_t)));
        if (gpuIndexBuffer == nullptr) {
            Prime::log("MeshResource", sourcePath.str().c_str(),
                "Index Buffer Failed");
            GPU::destroyBuffer(device, gpuBuffer);
            gpuBuffer = nullptr;
            return false;
        }

        Prime::log("MeshResource", sourcePath.str().c_str(),
            "Uploaded %zu verts (%u KB) + %zu indices (%u KB), %zu tris",
            data.vertices.size(),
            (unsigned)((data.vertices.size() * sizeof(Vertex)) / 1024),
            data.indices.size(),
            (unsigned)((data.indices.size() * sizeof(uint32_t)) / 1024),
            data.triangleCount());

        return true;
    }

    // -----------------------------------------------------------------------
    // ResourceCache
    // -----------------------------------------------------------------------

    std::shared_ptr<MeshResource> ResourceCache::getMesh(GPU::Device* device,
                                                         const FileSystem::Path& path) {
        // NORMALISE FIRST. "assets/./crate.obj" and "assets/crate.obj" are the
        // same file, so they must be the same cache entry - otherwise the same
        // model is parsed and uploaded twice, which is the exact thing this
        // cache exists to prevent.
        FileSystem::Path normalised = FileSystem::normalise(path);
        std::string key = normalised.str();

        // Already loaded? Return the SAME object. This is the whole point.
        auto it = resources.find(key);
        if (it != resources.end()) {
            return it->second;
        }

        // First request for this path: parse, upload, store.
        MeshData parsed = Resources::loadObj(normalised);
        if (parsed.empty()) {
            Prime::log("ResourceCache", key.c_str(),
                "Load Failed Or Empty - Not Cached");
            return nullptr;
        }

        auto resource = std::make_shared<MeshResource>();
        if (!resource->upload(device, std::move(parsed), normalised)) {
            return nullptr;
        }

        resources.emplace(key, resource);
        Prime::log("ResourceCache", key.c_str(),
            "Cached (%zu resources total)", resources.size());
        return resource;
    }

    void ResourceCache::clear() {
        // Dropping the map releases the cache's own reference to each resource.
        // If nothing else holds one, the resource's destructor releases its GPU
        // buffer - which must happen while the device is still alive.
        resources.clear();
    }

    ResourceCache& resourceCache() {
        // Function-local static: constructed on first use, destroyed at exit in
        // reverse order of construction. The same pattern as handleTable() and
        // bindingRegistry().
        static ResourceCache cache;
        return cache;
    }

}
