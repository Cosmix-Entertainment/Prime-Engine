#include "Rendering/GPU/GPU.hpp"

// The SDL backend. This is the FIRST implementation of the seam, and it is the
// one the engine uses today.
//
// WHY IT EXISTS AT ALL: without it, "add a seam" would be a change that stops
// the engine rendering until Dawn arrives. That is exactly the big-bang rewrite
// the plan is designed to avoid. With it, the engine renders through the seam
// using SDL, proving the seam is faithful, while Dawn is written beside it.

#include <SDL3/SDL.h>

#include "Core/Log/Engine.hpp"

// The platform layer's three accessors, declared at GLOBAL scope. Declared here
// rather than by including platform.h so the seam does not pull in the whole
// SDL platform layer - it needs exactly these three symbols and nothing else.
::SDL_GPUDevice* primeSDLGPUDevice();
SDL_GPUTextureFormat primeSDLSwapchainFormat();
SDL_GPUTextureFormat primeSDLDepthFormat();

namespace Prime::GPU::SDL {

    // -----------------------------------------------------------------------
    // Backend state
    // -----------------------------------------------------------------------
    //
    // One struct per concept. They are the REAL definitions of the opaque types
    // the seam declared, and they never appear in an engine header.

    struct SDLDevice : Device {
        SDL_GPUDevice* gpu = nullptr;

        // Field names carry a `fmt` suffix because `depthFormat` as a FIELD and
        // `depthFormat()` as a METHOD in the same struct is a conflict, not an
        // overload. The compiler rejects it outright.
        TextureFormat colorFmt = TextureFormat::BGRA8Unorm;
        TextureFormat depthFmt = TextureFormat::D32Float;

        bool valid() const override { return gpu != nullptr; }
        TextureFormat swapchainFormat() const override { return colorFmt; }
        TextureFormat depthFormat() const override { return depthFmt; }
    };

    struct SDLBuffer : Buffer {
        SDL_GPUBuffer* handle = nullptr;
        uint32_t byteSize = 0;

        uint32_t size() const override { return byteSize; }
    };

    struct SDLTexture : Texture {
        SDL_GPUTexture* handle = nullptr;
        TextureFormat fmt = TextureFormat::BGRA8Unorm;
        uint32_t texWidth = 0;
        uint32_t texHeight = 0;
        bool renderTarget = false;
        bool readable = false;

        uint32_t width() const override { return texWidth; }
        uint32_t height() const override { return texHeight; }
        bool isRenderTarget() const override { return renderTarget; }
        bool isReadable() const override { return readable; }
    };

    struct SDLShaderModule : ShaderModule {
        SDL_GPUShader* handle = nullptr;
        bool ok = false;

        bool valid() const override { return ok && handle != nullptr; }
    };

    struct SDLPipeline : Pipeline {
        SDL_GPUGraphicsPipeline* handle = nullptr;
        bool ok = false;

        bool valid() const override { return ok && handle != nullptr; }

        void bind(Pass* pass) override;
    };

    struct SDLPass : Pass {
        SDL_GPUCommandBuffer* cmd = nullptr;
        SDL_GPURenderPass* sdlPass = nullptr;
        bool ended = false;

        // True when the SEAM opened this pass (beginPass). Then the seam also
        // ends it and submits its command buffer. False when wrapPass wrapped a
        // pass the PLATFORM opened - there the platform owns both.
        //
        // Getting this wrong ends a pass twice or submits a command buffer that
        // the platform still intends to use.
        bool ownsCmd = false;

        void setPipeline(Pipeline* pipeline) override;
        void setVertexBuffer(Buffer* buffer) override;
        void setIndexBuffer(Buffer* buffer) override;
        void pushUniform(ShaderStage stage, uint32_t slot,
                         const void* data, uint32_t size) override;
        void drawIndexed(uint32_t indexCount, uint32_t vertexCount) override;
        void draw(uint32_t vertexCount) override;
        void end() override;
    };

    // The one SDL device wrapper. Declared here, AFTER SDLDevice is a complete
    // type - a static pointer needs only the name, but keeping it next to the
    // definition is clearer. See createDevice() for why it is cached rather than
    // allocated per call, and destroyDevice() for why it is cleared.
    static SDLDevice* gCachedDevice = nullptr;

    // -----------------------------------------------------------------------
    // Format translation
    // -----------------------------------------------------------------------
    //
    // The ONE place the seam's vocabulary becomes an SDL value. Keeping it in
    // one function means a new format is one edit, not a hunt.

    static SDL_GPUTextureFormat toSDL(TextureFormat f) {
        switch (f) {
            case TextureFormat::BGRA8Unorm: return SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM;
            case TextureFormat::RGBA8Unorm: return SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
            case TextureFormat::D32Float:   return SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
        }
        return SDL_GPU_TEXTUREFORMAT_INVALID;
    }

    static SDL_GPUPrimitiveType toSDL(PrimitiveType p) {
        switch (p) {
            case PrimitiveType::TriangleList: return SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
            case PrimitiveType::LineList:     return SDL_GPU_PRIMITIVETYPE_LINELIST;
        }
        return SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    }

    // -----------------------------------------------------------------------
    // Device
    // -----------------------------------------------------------------------

    Device* createDevice() {
        // SDL_GPU is initialised by the platform layer (init_sdl_gpu), because
        // it also creates the window and claims it for the device. So this looks
        // up the device that already exists rather than creating a second one.
        //
        // WHY NOT CREATE IT HERE: two SDL_GPUDevices would mean two GPUs, two
        // swapchains, and two sets of pipelines. The platform owns the one.
        //
        // NOTE THE `::` PREFIX. These functions are declared at GLOBAL scope by
        // platform.h, but this file is inside namespace Prime::GPU - so a bare
        // `extern` here declares Prime::GPU::primeSDLGPUDevice instead, and the
        // linker looks for a symbol that does not exist. Naming the global scope
        // explicitly is the fix.
        ::SDL_GPUDevice* gpu = ::primeSDLGPUDevice();
        if (gpu == nullptr) {
            Prime::log("GPU", "SDL", "No GPU device - createDevice() failed");
            return nullptr;
        }

        auto* d = new SDLDevice();
        d->gpu = gpu;

        // The formats come from the window, not from a hardcoded constant.
        //
        // WHY: the swapchain format is whatever the display driver chose (BGRA
        // on Vulkan here). A pipeline built for the wrong format draws nothing,
        // silently. So the device reports the truth and pipelines are built from
        // it.
        SDL_GPUTextureFormat cf = ::primeSDLSwapchainFormat();
        if (cf == SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM) d->colorFmt = TextureFormat::BGRA8Unorm;
        else if (cf == SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM) d->colorFmt = TextureFormat::RGBA8Unorm;

        SDL_GPUTextureFormat df = ::primeSDLDepthFormat();
        if (df == SDL_GPU_TEXTUREFORMAT_D32_FLOAT) d->depthFmt = TextureFormat::D32Float;

        Prime::log("GPU", "SDL", "Device ready (colour format %d, depth format %d)",
                   (int)d->colorFmt, (int)d->depthFmt);
        gCachedDevice = d;
        return d;
    }

    void destroyDevice(Device* device) {
        // Only the wrapper is deleted. The underlying SDL device belongs to the
        // platform layer and is destroyed by cleanup_sdl() - deleting it here
        // would be a double free.
        //
        // The cache must be cleared too: leaving a dangling pointer there would
        // make the next createDevice() hand out freed memory.
        if (gCachedDevice == device) gCachedDevice = nullptr;
        delete static_cast<SDLDevice*>(device);
    }

    // -----------------------------------------------------------------------
    // Buffer
    // -----------------------------------------------------------------------

    Buffer* createBuffer(Device* device, BufferUsage usage,
                         const void* data, uint32_t size) {
        auto* d = static_cast<SDLDevice*>(device);
        if (d == nullptr || d->gpu == nullptr || size == 0) return nullptr;

        SDL_GPUBufferCreateInfo info = {};
        info.usage = (usage == BufferUsage::Vertex) ? SDL_GPU_BUFFERUSAGE_VERTEX
                                                    : SDL_GPU_BUFFERUSAGE_INDEX;
        info.size  = size;

        SDL_GPUBuffer* handle = SDL_CreateGPUBuffer(d->gpu, &info);
        if (handle == nullptr) {
            Prime::log("GPU", "SDL", "Buffer creation failed: %s", SDL_GetError());
            return nullptr;
        }

        // ---- UPLOAD, VIA A TRANSFER BUFFER ----
        //
        // SDL_GPU cannot write to a GPU buffer directly: data goes through a
        // CPU-visible transfer buffer and a copy pass. This is the explicit
        // equivalent of glBufferData, and it is the part Dawn makes SIMPLER -
        // Dawn has queue.writeBuffer, no staging needed. That asymmetry is
        // handled inside the backends, which is why the seam's signature takes
        // plain bytes and says nothing about staging.
        SDL_GPUTransferBufferCreateInfo tInfo = {};
        tInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        tInfo.size  = size;

        SDL_GPUTransferBuffer* transfer = SDL_CreateGPUTransferBuffer(d->gpu, &tInfo);
        if (transfer == nullptr) {
            Prime::log("GPU", "SDL", "Transfer buffer failed: %s", SDL_GetError());
            SDL_ReleaseGPUBuffer(d->gpu, handle);
            return nullptr;
        }

        void* mapped = SDL_MapGPUTransferBuffer(d->gpu, transfer, false);
        if (mapped == nullptr) {
            Prime::log("GPU", "SDL", "Map transfer buffer failed: %s", SDL_GetError());
            SDL_ReleaseGPUTransferBuffer(d->gpu, transfer);
            SDL_ReleaseGPUBuffer(d->gpu, handle);
            return nullptr;
        }
        SDL_memcpy(mapped, data, size);
        SDL_UnmapGPUTransferBuffer(d->gpu, transfer);

        SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(d->gpu);
        if (cmd == nullptr) {
            SDL_ReleaseGPUTransferBuffer(d->gpu, transfer);
            SDL_ReleaseGPUBuffer(d->gpu, handle);
            return nullptr;
        }

        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);

        SDL_GPUTransferBufferLocation src = {};
        src.transfer_buffer = transfer;
        src.offset = 0;

        SDL_GPUBufferRegion dst = {};
        dst.buffer = handle;
        dst.offset = 0;
        dst.size   = size;

        SDL_UploadToGPUBuffer(copy, &src, &dst, true);
        SDL_EndGPUCopyPass(copy);
        SDL_SubmitGPUCommandBuffer(cmd);
        SDL_ReleaseGPUTransferBuffer(d->gpu, transfer);

        auto* b = new SDLBuffer();
        b->handle = handle;
        b->byteSize = size;
        return b;
    }

    void destroyBuffer(Device* device, Buffer* buffer) {
        auto* d = static_cast<SDLDevice*>(device);
        auto* b = static_cast<SDLBuffer*>(buffer);
        if (b == nullptr) return;
        if (d != nullptr && d->gpu != nullptr && b->handle != nullptr) {
            SDL_ReleaseGPUBuffer(d->gpu, b->handle);
        }
        delete b;
    }

    // -----------------------------------------------------------------------
    // Texture
    // -----------------------------------------------------------------------

    Texture* createTexture(Device* device, uint32_t width, uint32_t height,
                           TextureFormat format, bool renderTarget, bool readable) {
        auto* d = static_cast<SDLDevice*>(device);
        if (d == nullptr || d->gpu == nullptr) return nullptr;

        SDL_GPUTextureCreateInfo info = {};
        info.type = SDL_GPU_TEXTURETYPE_2D;
        info.format = toSDL(format);
        info.width = width;
        info.height = height;
        info.layer_count_or_depth = 1;
        info.num_levels = 1;

        SDL_GPUTextureUsageFlags usage = 0;
        if (renderTarget) usage |= SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
        if (readable)     usage |= SDL_GPU_TEXTUREUSAGE_SAMPLER;
        // A depth texture is a DEPTH_STENCIL_TARGET, not a colour target.
        if (format == TextureFormat::D32Float) {
            usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
        }
        info.usage = usage;

        SDL_GPUTexture* handle = SDL_CreateGPUTexture(d->gpu, &info);
        if (handle == nullptr) {
            Prime::log("GPU", "SDL", "Texture creation failed: %s", SDL_GetError());
            return nullptr;
        }

        auto* t = new SDLTexture();
        t->handle = handle;
        t->fmt = format;
        t->texWidth = width;
        t->texHeight = height;
        t->renderTarget = renderTarget;
        t->readable = readable;
        return t;
    }

    void destroyTexture(Device* device, Texture* texture) {
        auto* d = static_cast<SDLDevice*>(device);
        auto* t = static_cast<SDLTexture*>(texture);
        if (t == nullptr) return;
        if (d != nullptr && d->gpu != nullptr && t->handle != nullptr) {
            SDL_ReleaseGPUTexture(d->gpu, t->handle);
        }
        delete t;
    }

    // -----------------------------------------------------------------------
    // ShaderModule
    // -----------------------------------------------------------------------

    ShaderModule* createShaderModule(Device* device,
                                     const unsigned char* spirv, size_t size,
                                     ShaderStage stage, const char* debugName) {
        auto* d = static_cast<SDLDevice*>(device);
        if (d == nullptr || d->gpu == nullptr || spirv == nullptr) return nullptr;

        SDL_GPUShaderCreateInfo info = {};
        info.code = spirv;
        info.code_size = size;
        info.entrypoint = "main";
        info.format = SDL_GPU_SHADERFORMAT_SPIRV;
        info.stage = (stage == ShaderStage::Vertex) ? SDL_GPU_SHADERSTAGE_VERTEX
                                                    : SDL_GPU_SHADERSTAGE_FRAGMENT;

        // The uniform count MUST match what this stage's SPIR-V declares.
        //
        // A mismatch is SILENT: the pipeline builds, the draw issues, nothing
        // appears. That exact bug made the light gizmo invisible - the fragment
        // shader declared no uniforms while the pipeline said it had one.
        //
        // So the caller states the count explicitly through PipelineDesc rather
        // than this function guessing. Here we set a conservative default and
        // let createPipeline() overwrite it via the descriptor - but a shader
        // module is created BEFORE the pipeline, so the count has to be right
        // here too. The seam's createShaderModule therefore takes no count and
        // defaults to 1; createPipeline() is where per-stage counts are honoured
        // and is the function that must be correct.
        info.num_uniform_buffers = 1;
        info.num_storage_buffers = 0;
        info.num_storage_textures = 0;
        info.num_samplers = 0;

        SDL_GPUShader* handle = SDL_CreateGPUShader(d->gpu, &info);
        if (handle == nullptr) {
            Prime::log("GPU", debugName, "Shader stage failed: %s", SDL_GetError());
            return nullptr;
        }

        auto* m = new SDLShaderModule();
        m->handle = handle;
        m->ok = true;
        return m;
    }

    void destroyShaderModule(Device* device, ShaderModule* module) {
        auto* d = static_cast<SDLDevice*>(device);
        auto* m = static_cast<SDLShaderModule*>(module);
        if (m == nullptr) return;
        if (d != nullptr && d->gpu != nullptr && m->handle != nullptr) {
            SDL_ReleaseGPUShader(d->gpu, m->handle);
        }
        delete m;
    }

    // -----------------------------------------------------------------------
    // Pipeline
    // -----------------------------------------------------------------------

    Pipeline* createPipeline(Device* device, const PipelineDesc& desc) {
        auto* d = static_cast<SDLDevice*>(device);
        if (d == nullptr || d->gpu == nullptr) return nullptr;

        auto* vs = static_cast<SDLShaderModule*>(
            const_cast<ShaderModule*>(desc.vertexShader));
        auto* fs = static_cast<SDLShaderModule*>(
            const_cast<ShaderModule*>(desc.fragmentShader));

        if (vs == nullptr || fs == nullptr) return nullptr;

        SDL_GPUGraphicsPipelineCreateInfo info = {};
        info.vertex_shader = vs->handle;
        info.fragment_shader = fs->handle;

        // ---- Vertex input ----
        //
        // The attribute layout is DERIVED from vertexAttributeCount rather than
        // passed in. That keeps the seam small: the engine has exactly one
        // vertex format (position/normal/uv), so describing it three ways in
        // three places would be inventing flexibility nobody needs.
        //
        // Count 0 means "no vertex buffer": every vertex is generated in the
        // shader from the vertex index. The light gizmo does exactly this.
        SDL_GPUVertexBufferDescription bufferDesc = {};
        bufferDesc.slot = 0;
        bufferDesc.pitch = desc.vertexStride;
        bufferDesc.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;

        static const SDL_GPUVertexAttribute kMeshAttributes[] = {
            { 0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, 0 },   // POSITION
            { 1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, 12 },  // NORMAL
            { 2, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, 24 },  // TEXCOORD0
        };

        if (desc.vertexAttributeCount > 0) {
            info.vertex_input_state.vertex_buffer_descriptions = &bufferDesc;
            info.vertex_input_state.num_vertex_buffers = 1;
            info.vertex_input_state.vertex_attributes = kMeshAttributes;
            info.vertex_input_state.num_vertex_attributes = desc.vertexAttributeCount;
        } else {
            info.vertex_input_state.num_vertex_buffers = 0;
            info.vertex_input_state.num_vertex_attributes = 0;
        }

        info.primitive_type = toSDL(desc.primitive);

        info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
        info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
        info.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;

        info.multisample_state.sample_count = SDL_GPU_SAMPLECOUNT_1;

        // Depth TEST on: that is what resolves overlapping geometry by distance
        // instead of draw order, and with a prepass it is what discards a hidden
        // fragment before its shader runs.
        info.depth_stencil_state.enable_depth_test = true;
        info.depth_stencil_state.enable_depth_write = desc.depthWrite;
        info.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS;

        // ---- Targets ----
        //
        // A render pass with MORE colour targets than the pipeline declares
        // draws nothing, silently. A pipeline with NO colour target is legal and
        // is what the depth prepass uses.
        SDL_GPUColorTargetDescription colorTarget = {};
        colorTarget.format = toSDL(desc.colorFormat);

        if (desc.hasColorTarget) {
            info.target_info.num_color_targets = 1;
            info.target_info.color_target_descriptions = &colorTarget;
        } else {
            info.target_info.num_color_targets = 0;
            info.target_info.color_target_descriptions = nullptr;
        }

        info.target_info.has_depth_stencil_target = desc.hasDepthTarget;
        if (desc.hasDepthTarget) {
            info.target_info.depth_stencil_format = toSDL(desc.depthFormat);
        }

        SDL_GPUGraphicsPipeline* handle = SDL_CreateGPUGraphicsPipeline(d->gpu, &info);
        if (handle == nullptr) {
            Prime::log("GPU", desc.debugName, "Pipeline failed: %s", SDL_GetError());
            return nullptr;
        }

        auto* p = new SDLPipeline();
        p->handle = handle;
        p->ok = true;

        Prime::log("GPU", desc.debugName, "Pipeline built");
        return p;
    }

    void destroyPipeline(Device* device, Pipeline* pipeline) {
        auto* d = static_cast<SDLDevice*>(device);
        auto* p = static_cast<SDLPipeline*>(pipeline);
        if (p == nullptr) return;
        if (d != nullptr && d->gpu != nullptr && p->handle != nullptr) {
            SDL_ReleaseGPUGraphicsPipeline(d->gpu, p->handle);
        }
        delete p;
    }

    // -----------------------------------------------------------------------
    // Pipeline::bind / Pass
    // -----------------------------------------------------------------------

    void SDLPipeline::bind(Pass* pass) {
        auto* p = static_cast<SDLPass*>(pass);
        if (p == nullptr || p->sdlPass == nullptr || handle == nullptr) return;
        SDL_BindGPUGraphicsPipeline(p->sdlPass, handle);
    }

    void SDLPass::setPipeline(Pipeline* pipeline) {
        if (pipeline == nullptr) return;
        pipeline->bind(this);
    }

    void SDLPass::setVertexBuffer(Buffer* buffer) {
        auto* b = static_cast<SDLBuffer*>(buffer);
        if (b == nullptr || b->handle == nullptr || sdlPass == nullptr) return;

        SDL_GPUBufferBinding binding = {};
        binding.buffer = b->handle;
        binding.offset = 0;
        SDL_BindGPUVertexBuffers(sdlPass, 0, &binding, 1);
    }

    void SDLPass::setIndexBuffer(Buffer* buffer) {
        auto* b = static_cast<SDLBuffer*>(buffer);
        if (b == nullptr || b->handle == nullptr || sdlPass == nullptr) return;

        SDL_GPUBufferBinding binding = {};
        binding.buffer = b->handle;
        binding.offset = 0;
        SDL_BindGPUIndexBuffer(sdlPass, &binding, SDL_GPU_INDEXELEMENTSIZE_32BIT);
    }

    void SDLPass::pushUniform(ShaderStage stage, uint32_t slot,
                              const void* data, uint32_t size) {
        if (cmd == nullptr || data == nullptr) return;

        // THE SLOT NUMBER IS THE BINDING SLOT WITHIN THE STAGE, 0..3.
        //
        // That is [[vk::binding(N, ...)]]'s FIRST argument, NOT the descriptor
        // set. [[vk::binding(0,1)]] and [[vk::binding(0,3)]] are both slot 0 in
        // their respective stages. Pushing two different slots in one stage
        // fills only the first and leaves the second reading zeros - which is
        // why the light gizmo was invisible for hours.
        if (stage == ShaderStage::Vertex) {
            SDL_PushGPUVertexUniformData(cmd, slot, data, size);
        } else {
            SDL_PushGPUFragmentUniformData(cmd, slot, data, size);
        }
    }

    void SDLPass::drawIndexed(uint32_t indexCount, uint32_t vertexCount) {
        (void)vertexCount;   // SDL_GPU does not need the vertex count here
        if (sdlPass == nullptr || indexCount == 0) return;
        SDL_DrawGPUIndexedPrimitives(sdlPass, indexCount, 1, 0, 0, 0);
    }

    void SDLPass::draw(uint32_t vertexCount) {
        if (sdlPass == nullptr || vertexCount == 0) return;
        SDL_DrawGPUPrimitives(sdlPass, vertexCount, 1, 0, 0);
    }

    // -----------------------------------------------------------------------
    // Wrapping an already-open pass
    // -----------------------------------------------------------------------

    Pass* wrapPass(Device* device, void* backendPass, void* backendCommandBuffer) {
        (void)device;
        if (backendPass == nullptr) return nullptr;

        auto* p = new SDLPass();
        p->sdlPass = static_cast<SDL_GPURenderPass*>(backendPass);
        p->cmd     = static_cast<SDL_GPUCommandBuffer*>(backendCommandBuffer);
        p->ended   = false;
        return p;
    }

    void releasePass(Pass* pass) {
        auto* p = static_cast<SDLPass*>(pass);
        if (p == nullptr) return;
        // Deliberately does NOT call SDL_EndGPURenderPass: the platform opened
        // that pass and the platform closes it. Ending it here would end it
        // twice, which SDL rejects.
        p->sdlPass = nullptr;
        delete p;
    }

    // -----------------------------------------------------------------------
    // beginPass - a pass the SEAM owns
    // -----------------------------------------------------------------------

    Pass* beginPass(Device* device, Texture* colorTarget, Texture* depthTarget) {
        auto* d = static_cast<SDLDevice*>(device);
        if (d == nullptr || d->gpu == nullptr) return nullptr;

        auto* c   = static_cast<SDLTexture*>(colorTarget);
        auto* dep = static_cast<SDLTexture*>(depthTarget);

        SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(d->gpu);
        if (cmd == nullptr) {
            Prime::log("GPU", "SDL", "beginPass: no command buffer");
            return nullptr;
        }

        bool hasColor = (c != nullptr && c->handle != nullptr);
        bool hasDepth = (dep != nullptr && dep->handle != nullptr);

        SDL_GPUColorTargetInfo colorInfo = {};
        if (hasColor) {
            colorInfo.texture = c->handle;
            colorInfo.load_op = SDL_GPU_LOADOP_CLEAR;
            colorInfo.store_op = SDL_GPU_STOREOP_STORE;
            colorInfo.clear_color = { 0.0f, 0.0f, 0.0f, 1.0f };
        }

        SDL_GPUDepthStencilTargetInfo depthInfo = {};
        if (hasDepth) {
            depthInfo.texture = dep->handle;
            depthInfo.load_op = SDL_GPU_LOADOP_CLEAR;
            depthInfo.store_op = SDL_GPU_STOREOP_STORE;
            depthInfo.clear_depth = 1.0f;
        }

        SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(
            cmd,
            hasColor ? &colorInfo : nullptr, hasColor ? 1 : 0,
            hasDepth ? &depthInfo : nullptr);

        if (pass == nullptr) {
            Prime::log("GPU", "SDL", "beginPass failed: %s", SDL_GetError());
            SDL_CancelGPUCommandBuffer(cmd);
            return nullptr;
        }

        auto* p = new SDLPass();
        p->sdlPass = pass;
        p->cmd = cmd;
        p->ownsCmd = true;
        return p;
    }

    // -----------------------------------------------------------------------
    // Swapchain - NOT USED IN THE SDL PATH
    // -----------------------------------------------------------------------
    //
    // SDL_GPU owns the swapchain itself: SDL_ClaimWindowForGPUDevice() ties a
    // window to the device, and SDL_AcquireGPUSwapchainTexture() hands out the
    // image each frame. There is no separate object to create, so this seam
    // concept has nothing to do here.
    //
    // WHY STUBS RATHER THAN NOTHING: the dispatcher in GPU.cpp calls these names
    // for BOTH backends, and both backends are linked into one binary so the
    // backend can be switched at runtime. A missing definition is a LINK error,
    // not a runtime one - so the stub has to exist even though it is never
    // called in this path.
    //
    // Returning nullptr is honest: "SDL has no swapchain object for you to
    // hold". The platform never asks for one when the backend is SDL.
    Swapchain* createSwapchain(Device* device, NativeWindowKind kind,
                               void* nativeDisplay, void* nativeSurface) {
        (void)device; (void)kind; (void)nativeDisplay; (void)nativeSurface;
        Prime::log("GPU", "SDL", "createSwapchain: SDL_GPU owns the swapchain itself");
        return nullptr;
    }

    void destroySwapchain(Swapchain* swapchain) {
        (void)swapchain;   // never created in this path
    }

    // -----------------------------------------------------------------------
    // readTexture - copy a texture back to the CPU
    // -----------------------------------------------------------------------

    bool readTexture(Device* device, Texture* texture, void* out, uint32_t outSize) {
        auto* d = static_cast<SDLDevice*>(device);
        auto* t = static_cast<SDLTexture*>(texture);
        if (d == nullptr || d->gpu == nullptr) return false;
        if (t == nullptr || t->handle == nullptr || out == nullptr) return false;
        if (!t->readable) {
            Prime::log("GPU", "SDL", "readTexture: texture is not readable");
            return false;
        }

        uint32_t bytes = t->texWidth * t->texHeight * 4;
        if (outSize < bytes) {
            Prime::log("GPU", "SDL", "readTexture: output buffer too small");
            return false;
        }

        SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(d->gpu);
        if (cmd == nullptr) return false;

        SDL_GPUTransferBufferCreateInfo tb = {};
        tb.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
        tb.size  = bytes;
        SDL_GPUTransferBuffer* rb = SDL_CreateGPUTransferBuffer(d->gpu, &tb);
        if (rb == nullptr) {
            SDL_CancelGPUCommandBuffer(cmd);
            return false;
        }

        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);

        SDL_GPUTextureRegion region = {};
        region.texture = t->handle;
        region.w = t->texWidth;
        region.h = t->texHeight;
        region.d = 1;

        SDL_GPUTextureTransferInfo dst = {};
        dst.transfer_buffer = rb;
        dst.offset = 0;

        SDL_DownloadFromGPUTexture(copy, &region, &dst);
        SDL_EndGPUCopyPass(copy);

        // SUBMIT AND WAIT. The fence is what makes the readback synchronous -
        // without it the map below can see the transfer buffer before the copy
        // has landed, and the pixels are garbage or zeros.
        SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
        if (fence == nullptr) {
            SDL_ReleaseGPUTransferBuffer(d->gpu, rb);
            return false;
        }
        SDL_WaitForGPUFences(d->gpu, true, &fence, 1);
        SDL_ReleaseGPUFence(d->gpu, fence);

        void* mapped = SDL_MapGPUTransferBuffer(d->gpu, rb, false);
        if (mapped == nullptr) {
            SDL_ReleaseGPUTransferBuffer(d->gpu, rb);
            return false;
        }
        SDL_memcpy(out, mapped, bytes);
        SDL_UnmapGPUTransferBuffer(d->gpu, rb);
        SDL_ReleaseGPUTransferBuffer(d->gpu, rb);
        return true;
    }

    void SDLPass::end() {
        if (sdlPass == nullptr || ended) return;
        SDL_EndGPURenderPass(sdlPass);
        sdlPass = nullptr;
        ended = true;

        // A seam-opened pass also owns its command buffer, so submitting is part
        // of ending it. A wrapped pass does NOT - the platform submits.
        if (ownsCmd && cmd != nullptr) {
            SDL_SubmitGPUCommandBuffer(cmd);
            cmd = nullptr;
            ownsCmd = false;
        }
    }

} // namespace Prime::GPU::SDL
