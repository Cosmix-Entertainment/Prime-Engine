#include "Rendering/GPU/GPU.hpp"

// ===========================================================================
// Engine/Rendering/GPU/GPU.cpp — the seam's dispatcher
// ===========================================================================
//
// WHAT THIS IS
// ------------
// The single place where a call like `Prime::GPU::createDevice()` becomes a call
// to a specific backend. Both backends are LINKED into the binary; this file
// picks one at runtime from PRIME_GPU_BACKEND.
//
// WHY A DISPATCHER AND NOT ONE BACKEND AT A TIME
// ----------------------------------------------
// The alternative is to compile only one backend per build. That works, but it
// means the two paths can never be compared in the same binary - and comparing
// them is exactly how Step 2 proved the seam faithful. Keeping both linked costs
// a few hundred KB and buys the ability to switch with an environment variable.
//
// WHY EACH BACKEND HAS ITS OWN NAMESPACE
// --------------------------------------
// Both backends define functions with the SAME signatures (createDevice,
// createBuffer, ...). If both defined them in Prime::GPU, the linker would
// collide on duplicate symbols. Giving each its own namespace removes the
// collision and leaves exactly ONE definition of each public name - here.
//
// WHAT THE DISPATCHER COSTS
// -------------------------
// One branch per call. These are coarse-grained operations (one per draw, one
// per buffer creation), so the cost is unmeasurable against the GPU work itself.
// A function pointer table would save nothing worth having and would make this
// file harder to read.

#include "Platform/SDL/platform.h"   // for primeGPUBackend()

namespace Prime::GPU {

    // -----------------------------------------------------------------------
    // The backends, declared explicitly
    // -----------------------------------------------------------------------
    //
    // Declared here rather than pulled in by including both backend .cpp files
    // (impossible) or a shared private header (unnecessary). Two small blocks of
    // declarations make the dispatch below readable and keep the seam's public
    // header free of backend knowledge.

    namespace SDL {
        Device*      createDevice();
        void         destroyDevice(Device*);
        Buffer*      createBuffer(Device*, BufferUsage, const void*, uint32_t);
        void         destroyBuffer(Device*, Buffer*);
        Texture*     createTexture(Device*, uint32_t, uint32_t, TextureFormat, bool, bool);
        void         destroyTexture(Device*, Texture*);
        ShaderModule* createShaderModule(Device*, const unsigned char*, size_t,
                                         ShaderStage, const char*);
        void         destroyShaderModule(Device*, ShaderModule*);
        Pipeline*    createPipeline(Device*, const PipelineDesc&);
        void         destroyPipeline(Device*, Pipeline*);
        Pass*        wrapPass(Device*, void*, void*);
        void         releasePass(Pass*);
        Pass*        beginPass(Device*, Texture*, Texture*);
        Swapchain*   createSwapchain(Device*, NativeWindowKind, void*, void*);
        void         destroySwapchain(Swapchain*);
        bool         readTexture(Device*, Texture*, void*, uint32_t);
    }

    namespace Dawn {
        Device*      createDevice();
        void         destroyDevice(Device*);
        Buffer*      createBuffer(Device*, BufferUsage, const void*, uint32_t);
        void         destroyBuffer(Device*, Buffer*);
        Texture*     createTexture(Device*, uint32_t, uint32_t, TextureFormat, bool, bool);
        void         destroyTexture(Device*, Texture*);
        ShaderModule* createShaderModule(Device*, const unsigned char*, size_t,
                                         ShaderStage, const char*);
        void         destroyShaderModule(Device*, ShaderModule*);
        Pipeline*    createPipeline(Device*, const PipelineDesc&);
        void         destroyPipeline(Device*, Pipeline*);
        Pass*        wrapPass(Device*, void*, void*);
        void         releasePass(Pass*);
        Pass*        beginPass(Device*, Texture*, Texture*);
        Swapchain*   createSwapchain(Device*, NativeWindowKind, void*, void*);
        void         destroySwapchain(Swapchain*);
        bool         readTexture(Device*, Texture*, void*, uint32_t);
    }

    // Read once, on first use. Calling primeGPUBackend() per dispatch would be
    // correct but pointless work on a path that runs thousands of times a frame.
    static bool useDawn() {
        static const bool dawn = (primeGPUBackend() == GPUBackend::Dawn);
        return dawn;
    }

    // -----------------------------------------------------------------------
    // Dispatch
    // -----------------------------------------------------------------------

    Device* createDevice() {
        return useDawn() ? Dawn::createDevice() : SDL::createDevice();
    }

    void destroyDevice(Device* device) {
        if (useDawn()) Dawn::destroyDevice(device);
        else           SDL::destroyDevice(device);
    }

    Buffer* createBuffer(Device* device, BufferUsage usage,
                         const void* data, uint32_t size) {
        return useDawn() ? Dawn::createBuffer(device, usage, data, size)
                         : SDL::createBuffer(device, usage, data, size);
    }

    void destroyBuffer(Device* device, Buffer* buffer) {
        if (useDawn()) Dawn::destroyBuffer(device, buffer);
        else           SDL::destroyBuffer(device, buffer);
    }

    Texture* createTexture(Device* device, uint32_t width, uint32_t height,
                           TextureFormat format, bool renderTarget, bool readable) {
        return useDawn()
                   ? Dawn::createTexture(device, width, height, format, renderTarget, readable)
                   : SDL::createTexture(device, width, height, format, renderTarget, readable);
    }

    void destroyTexture(Device* device, Texture* texture) {
        if (useDawn()) Dawn::destroyTexture(device, texture);
        else           SDL::destroyTexture(device, texture);
    }

    ShaderModule* createShaderModule(Device* device,
                                     const unsigned char* spirv, size_t size,
                                     ShaderStage stage, const char* debugName) {
        return useDawn()
                   ? Dawn::createShaderModule(device, spirv, size, stage, debugName)
                   : SDL::createShaderModule(device, spirv, size, stage, debugName);
    }

    void destroyShaderModule(Device* device, ShaderModule* module) {
        if (useDawn()) Dawn::destroyShaderModule(device, module);
        else           SDL::destroyShaderModule(device, module);
    }

    Pipeline* createPipeline(Device* device, const PipelineDesc& desc) {
        return useDawn() ? Dawn::createPipeline(device, desc)
                         : SDL::createPipeline(device, desc);
    }

    void destroyPipeline(Device* device, Pipeline* pipeline) {
        if (useDawn()) Dawn::destroyPipeline(device, pipeline);
        else           SDL::destroyPipeline(device, pipeline);
    }

    Pass* wrapPass(Device* device, void* backendPass, void* backendCommandBuffer) {
        return useDawn()
                   ? Dawn::wrapPass(device, backendPass, backendCommandBuffer)
                   : SDL::wrapPass(device, backendPass, backendCommandBuffer);
    }

    void releasePass(Pass* pass) {
        // A Pass knows which backend made it only by its vtable, so the dispatch
        // here has to follow the same global choice. That is safe because the
        // backend cannot change mid-run - primeGPUBackend() reads the
        // environment once and caches it.
        if (useDawn()) Dawn::releasePass(pass);
        else           SDL::releasePass(pass);
    }

    Pass* beginPass(Device* device, Texture* colorTarget, Texture* depthTarget) {
        return useDawn() ? Dawn::beginPass(device, colorTarget, depthTarget)
                         : SDL::beginPass(device, colorTarget, depthTarget);
    }

    Swapchain* createSwapchain(Device* device, NativeWindowKind kind,
                               void* nativeDisplay, void* nativeSurface) {
        return useDawn()
                   ? Dawn::createSwapchain(device, kind, nativeDisplay, nativeSurface)
                   : SDL::createSwapchain(device, kind, nativeDisplay, nativeSurface);
    }

    void destroySwapchain(Swapchain* swapchain) {
        if (useDawn()) Dawn::destroySwapchain(swapchain);
        else           SDL::destroySwapchain(swapchain);
    }

    bool readTexture(Device* device, Texture* texture, void* out, uint32_t outSize) {
        return useDawn() ? Dawn::readTexture(device, texture, out, outSize)
                         : SDL::readTexture(device, texture, out, outSize);
    }

} // namespace Prime::GPU
