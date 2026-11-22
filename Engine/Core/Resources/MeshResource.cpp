#include "MeshResource.hpp"

#include "Loaders/ObjLoader.hpp"

#include "../Log/Engine.hpp"

#include <cstring>

namespace Prime {

    MeshResource::~MeshResource() {
        // GPU objects are not garbage collected: every handle must be released.
        //
        // ORDER MATTERS AT SHUTDOWN. These buffers must be released while the
        // device is still alive, so shutdown is: resourceCache().clear() FIRST,
        // then SDL_DestroyGPUDevice. Releasing after the device is gone is a
        // use-after-free.
        if (releaseDevice != nullptr) {
            if (gpuIndexBuffer != nullptr) {
                SDL_ReleaseGPUBuffer(releaseDevice, gpuIndexBuffer);
                gpuIndexBuffer = nullptr;
            }
            if (gpuBuffer != nullptr) {
                SDL_ReleaseGPUBuffer(releaseDevice, gpuBuffer);
                gpuBuffer = nullptr;
            }
        }
    }

    bool MeshResource::upload(SDL_GPUDevice* device, MeshData&& newData,
                              const FileSystem::Path& sourcePathIn) {
        if (device == nullptr) return false;
        if (newData.empty())  return false;

        data = std::move(newData);
        sourcePath = sourcePathIn;
        releaseDevice = device;

        // STEP 1: create the GPU vertex buffer, sized to the real geometry.
        //
        // Unlike the old hardcoded triangle, this is sized from the data - so
        // the same code uploads a 3-vertex triangle or a 100k-triangle model.
        SDL_GPUBufferCreateInfo bufferInfo = {};
        bufferInfo.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
        bufferInfo.size  = (Uint32)(data.vertices.size() * sizeof(Vertex));

        gpuBuffer = SDL_CreateGPUBuffer(device, &bufferInfo);
        if (gpuBuffer == nullptr) {
            Prime::log("MeshResource", sourcePath.str().c_str(),
                "Vertex Buffer Failed: %s", SDL_GetError());
            return false;
        }

        // STEP 2: stage the data in a CPU-visible transfer buffer.
        //
        // SDL_GPU cannot write to a GPU buffer directly - data goes through a
        // transfer buffer and a copy pass, which is the explicit equivalent of
        // glBufferData.
        SDL_GPUTransferBufferCreateInfo transferInfo = {};
        transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        transferInfo.size  = bufferInfo.size;

        SDL_GPUTransferBuffer* transfer = SDL_CreateGPUTransferBuffer(device, &transferInfo);
        if (transfer == nullptr) {
            Prime::log("MeshResource", sourcePath.str().c_str(),
                "Transfer Buffer Failed: %s", SDL_GetError());
            SDL_ReleaseGPUBuffer(device, gpuBuffer);
            gpuBuffer = nullptr;
            return false;
        }

        void* mapped = SDL_MapGPUTransferBuffer(device, transfer, false);
        if (mapped == nullptr) {
            Prime::log("MeshResource", sourcePath.str().c_str(),
                "Map Transfer Buffer Failed: %s", SDL_GetError());
            SDL_ReleaseGPUTransferBuffer(device, transfer);
            SDL_ReleaseGPUBuffer(device, gpuBuffer);
            gpuBuffer = nullptr;
            return false;
        }
        std::memcpy(mapped, data.vertices.data(), bufferInfo.size);
        SDL_UnmapGPUTransferBuffer(device, transfer);

        // STEP 3: record the upload and submit it once.
        //
        // A one-off upload does not belong in the per-frame command buffer, so
        // it gets its own - exactly as the old Mesh constructor did.
        SDL_GPUCommandBuffer* uploadCmd = SDL_AcquireGPUCommandBuffer(device);
        if (uploadCmd == nullptr) {
            Prime::log("MeshResource", sourcePath.str().c_str(),
                "Acquire Upload Command Buffer Failed: %s", SDL_GetError());
            SDL_ReleaseGPUTransferBuffer(device, transfer);
            SDL_ReleaseGPUBuffer(device, gpuBuffer);
            gpuBuffer = nullptr;
            return false;
        }

        SDL_GPUCopyPass* copyPass = SDL_BeginGPUCopyPass(uploadCmd);
        SDL_GPUTransferBufferLocation source = {};
        source.transfer_buffer = transfer;
        source.offset = 0;

        SDL_GPUBufferRegion destination = {};
        destination.buffer = gpuBuffer;
        destination.offset = 0;
        destination.size   = bufferInfo.size;

        SDL_UploadToGPUBuffer(copyPass, &source, &destination, true);
        SDL_EndGPUCopyPass(copyPass);
        SDL_SubmitGPUCommandBuffer(uploadCmd);
        SDL_ReleaseGPUTransferBuffer(device, transfer);

        // STEP 4: the index buffer, same transfer-buffer dance.
        //
        // Indices are 32-bit (uint32_t), so the byte size is count * 4.
        SDL_GPUBufferCreateInfo indexInfo = {};
        indexInfo.usage = SDL_GPU_BUFFERUSAGE_INDEX;
        indexInfo.size  = (Uint32)(data.indices.size() * sizeof(uint32_t));

        gpuIndexBuffer = SDL_CreateGPUBuffer(device, &indexInfo);
        if (gpuIndexBuffer == nullptr) {
            Prime::log("MeshResource", sourcePath.str().c_str(),
                "Index Buffer Failed: %s", SDL_GetError());
            SDL_ReleaseGPUBuffer(device, gpuBuffer);
            gpuBuffer = nullptr;
            return false;
        }

        SDL_GPUTransferBufferCreateInfo indexTransferInfo = {};
        indexTransferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        indexTransferInfo.size  = indexInfo.size;

        SDL_GPUTransferBuffer* indexTransfer =
            SDL_CreateGPUTransferBuffer(device, &indexTransferInfo);
        if (indexTransfer == nullptr) {
            Prime::log("MeshResource", sourcePath.str().c_str(),
                "Index Transfer Buffer Failed: %s", SDL_GetError());
            SDL_ReleaseGPUBuffer(device, gpuIndexBuffer);
            gpuIndexBuffer = nullptr;
            SDL_ReleaseGPUBuffer(device, gpuBuffer);
            gpuBuffer = nullptr;
            return false;
        }

        void* indexMapped = SDL_MapGPUTransferBuffer(device, indexTransfer, false);
        if (indexMapped == nullptr) {
            Prime::log("MeshResource", sourcePath.str().c_str(),
                "Map Index Transfer Buffer Failed: %s", SDL_GetError());
            SDL_ReleaseGPUTransferBuffer(device, indexTransfer);
            SDL_ReleaseGPUBuffer(device, gpuIndexBuffer);
            gpuIndexBuffer = nullptr;
            SDL_ReleaseGPUBuffer(device, gpuBuffer);
            gpuBuffer = nullptr;
            return false;
        }
        std::memcpy(indexMapped, data.indices.data(), indexInfo.size);
        SDL_UnmapGPUTransferBuffer(device, indexTransfer);

        SDL_GPUCommandBuffer* indexCmd = SDL_AcquireGPUCommandBuffer(device);
        if (indexCmd == nullptr) {
            Prime::log("MeshResource", sourcePath.str().c_str(),
                "Acquire Index Upload Command Buffer Failed: %s", SDL_GetError());
            SDL_ReleaseGPUTransferBuffer(device, indexTransfer);
            SDL_ReleaseGPUBuffer(device, gpuIndexBuffer);
            gpuIndexBuffer = nullptr;
            SDL_ReleaseGPUBuffer(device, gpuBuffer);
            gpuBuffer = nullptr;
            return false;
        }

        SDL_GPUCopyPass* indexCopyPass = SDL_BeginGPUCopyPass(indexCmd);
        SDL_GPUTransferBufferLocation indexSource = {};
        indexSource.transfer_buffer = indexTransfer;
        indexSource.offset = 0;

        SDL_GPUBufferRegion indexDestination = {};
        indexDestination.buffer = gpuIndexBuffer;
        indexDestination.offset = 0;
        indexDestination.size   = indexInfo.size;

        SDL_UploadToGPUBuffer(indexCopyPass, &indexSource, &indexDestination, true);
        SDL_EndGPUCopyPass(indexCopyPass);
        SDL_SubmitGPUCommandBuffer(indexCmd);
        SDL_ReleaseGPUTransferBuffer(device, indexTransfer);

        Prime::log("MeshResource", sourcePath.str().c_str(),
            "Uploaded %zu verts (%u KB) + %zu indices (%u KB), %zu tris",
            data.vertices.size(), (unsigned)(bufferInfo.size / 1024),
            data.indices.size(), (unsigned)(indexInfo.size / 1024),
            data.triangleCount());

        return true;
    }

    // -----------------------------------------------------------------------
    // ResourceCache
    // -----------------------------------------------------------------------

    std::shared_ptr<MeshResource> ResourceCache::getMesh(SDL_GPUDevice* device,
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
