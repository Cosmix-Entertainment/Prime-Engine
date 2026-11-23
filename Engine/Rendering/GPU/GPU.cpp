#include "Rendering/GPU/GPU.hpp"

// ===========================================================================
// Engine/Rendering/GPU/GPU.cpp — the seam's front door
// ===========================================================================
//
// WHAT THIS IS
// ------------
// The single place where a call like `Prime::GPU::createDevice()` becomes a call
// to the implementation. It exists so the seam's public names live in
// `Prime::GPU`, while the implementation lives in `Prime::GPU::Dawn`.
//
// WHY THERE IS STILL A NAMESPACE LAYER
// ------------------------------------
// Step 4 removed SDL_GPU, so there is only one backend now and no runtime
// switch. The indirection is kept anyway for two reasons:
//
//   1. `GPU_Dawn.cpp` includes <webgpu/webgpu_cpp.h>. Keeping its definitions in
//      their own namespace means this header stays free of Dawn types, so the
//      engine can include GPU.hpp without dragging WebGPU into every file.
//
//   2. Adding a second backend later (a compute-only one, a null backend for
//      tests) is then an additive change: a new namespace plus a few forwarders
//      here, not a rewrite of every call site.
//
// WHAT IT COSTS
// -------------
// One call, no branch. The compiler inlines these trivially at -O2, and at -O0
// they are a handful of instructions against GPU work measured in milliseconds.

namespace Prime::GPU {

    // The implementation, declared explicitly. Including GPU_Dawn.cpp is
    // impossible, and a shared private header would be more machinery than two
    // short blocks of declarations.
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

    // -----------------------------------------------------------------------
    // Forwarding
    // -----------------------------------------------------------------------

    Device* createDevice() {
        return Dawn::createDevice();
    }

    void destroyDevice(Device* device) {
        Dawn::destroyDevice(device);
    }

    Buffer* createBuffer(Device* device, BufferUsage usage,
                         const void* data, uint32_t size) {
        return Dawn::createBuffer(device, usage, data, size);
    }

    void destroyBuffer(Device* device, Buffer* buffer) {
        Dawn::destroyBuffer(device, buffer);
    }

    Texture* createTexture(Device* device, uint32_t width, uint32_t height,
                           TextureFormat format, bool renderTarget, bool readable) {
        return Dawn::createTexture(device, width, height, format, renderTarget, readable);
    }

    void destroyTexture(Device* device, Texture* texture) {
        Dawn::destroyTexture(device, texture);
    }

    ShaderModule* createShaderModule(Device* device,
                                     const unsigned char* spirv, size_t size,
                                     ShaderStage stage, const char* debugName) {
        return Dawn::createShaderModule(device, spirv, size, stage, debugName);
    }

    void destroyShaderModule(Device* device, ShaderModule* module) {
        Dawn::destroyShaderModule(device, module);
    }

    Pipeline* createPipeline(Device* device, const PipelineDesc& desc) {
        return Dawn::createPipeline(device, desc);
    }

    void destroyPipeline(Device* device, Pipeline* pipeline) {
        Dawn::destroyPipeline(device, pipeline);
    }

    Pass* wrapPass(Device* device, void* backendPass, void* backendCommandBuffer) {
        return Dawn::wrapPass(device, backendPass, backendCommandBuffer);
    }

    void releasePass(Pass* pass) {
        Dawn::releasePass(pass);
    }

    Pass* beginPass(Device* device, Texture* colorTarget, Texture* depthTarget) {
        return Dawn::beginPass(device, colorTarget, depthTarget);
    }

    Swapchain* createSwapchain(Device* device, NativeWindowKind kind,
                               void* nativeDisplay, void* nativeSurface) {
        return Dawn::createSwapchain(device, kind, nativeDisplay, nativeSurface);
    }

    void destroySwapchain(Swapchain* swapchain) {
        Dawn::destroySwapchain(swapchain);
    }

    bool readTexture(Device* device, Texture* texture, void* out, uint32_t outSize) {
        return Dawn::readTexture(device, texture, out, outSize);
    }

} // namespace Prime::GPU
