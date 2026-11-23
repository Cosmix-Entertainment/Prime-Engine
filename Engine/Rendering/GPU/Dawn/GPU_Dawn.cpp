#include "Rendering/GPU/GPU.hpp"

// ===========================================================================
// Engine/Rendering/GPU/Dawn/GPU_Dawn.cpp — the second backend
// ===========================================================================
//
// Same seam as the SDL backend. The engine cannot tell them apart, which is the
// entire point: when both draw the same pixels, the seam is proven faithful and
// the backend is interchangeable.
//
// WHAT IS GENUINELY DIFFERENT FROM SDL
// ------------------------------------
//   1. NO PUSH CONSTANTS. SDL pushes per-draw uniforms straight into the command
//      buffer. WebGPU cannot. Per-draw data needs a uniform buffer plus a
//      DYNAMIC OFFSET selecting a slice. That is the biggest change here: the
//      pass owns a uniform ring buffer and records an offset per push.
//
//   2. NO STAGING FOR BUFFER UPLOADS. SDL needs a transfer buffer, a copy pass,
//      map/memcpy/unmap and a submit. Dawn has Queue::WriteBuffer — one call.
//
//   3. EXPLICIT BIND GROUP LAYOUTS. WebGPU requires every binding to be declared
//      in a PipelineLayout. Slang emits [[vk::binding(0,1)]] and [[vk::binding(0,3)]],
//      i.e. descriptor sets 1 and 3 — and Dawn maps descriptor set N to BIND
//      GROUP N. So the engine's existing shaders map directly, with no shader
//      rewrite. Groups 0 and 2 are declared empty because a PipelineLayout's
//      array is indexed by group number and must be contiguous.
//
//   4. EXPLICIT RENDER PASSES. SDL begins a pass with a target struct. WebGPU
//      needs a CommandEncoder, then BeginRenderPass, then Finish, then Submit.
//
// WHAT IS THE SAME
// ----------------
// Pipelines are still immutable, fixed-function state is still baked at
// creation, a pass still owns the draws, and pixels still come back to the CPU.

#include <webgpu/webgpu_cpp.h>

#include "Core/Log/Engine.hpp"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>

namespace Prime::GPU::Dawn {

    // -----------------------------------------------------------------------
    // Small helpers
    // -----------------------------------------------------------------------

    // Round `v` up to a multiple of `a`.
    //
    // WHY THIS EXISTS: two separate alignment rules bite in WebGPU, and both fail
    // silently rather than loudly:
    //   * uniform buffer offsets must be a multiple of
    //     minUniformBufferOffsetAlignment (typically 256)
    //   * texture readback bytesPerRow must be a multiple of 256
    static uint32_t alignTo(uint32_t v, uint32_t a) {
        if (a == 0) return v;
        return ((v + a - 1) / a) * a;
    }

    static wgpu::TextureFormat toDawn(TextureFormat f) {
        switch (f) {
            case TextureFormat::BGRA8Unorm: return wgpu::TextureFormat::BGRA8Unorm;
            case TextureFormat::RGBA8Unorm: return wgpu::TextureFormat::RGBA8Unorm;
            case TextureFormat::D32Float:   return wgpu::TextureFormat::Depth32Float;
        }
        return wgpu::TextureFormat::Undefined;
    }

    static wgpu::PrimitiveTopology toDawn(PrimitiveType p) {
        switch (p) {
            case PrimitiveType::TriangleList: return wgpu::PrimitiveTopology::TriangleList;
            case PrimitiveType::LineList:     return wgpu::PrimitiveTopology::LineList;
        }
        return wgpu::PrimitiveTopology::TriangleList;
    }

    // -----------------------------------------------------------------------
    // Backend structs
    // -----------------------------------------------------------------------

    struct DawnDevice : Device {
        wgpu::Instance instance;
        wgpu::Adapter  adapter;
        wgpu::Device   device;
        wgpu::Queue    queue;

        TextureFormat colorFmt = TextureFormat::BGRA8Unorm;
        TextureFormat depthFmt = TextureFormat::D32Float;

        // The uniform alignment the driver demands. Read from the device limits
        // rather than assumed: 256 is typical but it is not guaranteed, and
        // getting it wrong makes every uniform read garbage.
        uint32_t uniformAlignment = 256;

        bool ok = false;

        bool valid() const override { return ok; }
        TextureFormat swapchainFormat() const override { return colorFmt; }
        TextureFormat depthFormat() const override { return depthFmt; }
    };

    struct DawnBuffer : Buffer {
        wgpu::Buffer buf;
        uint32_t byteSize = 0;
        uint32_t size() const override { return byteSize; }
    };

    struct DawnTexture : Texture {
        wgpu::Texture     tex;
        wgpu::TextureView view;

        // True when this wrapper refers to a SWAPCHAIN image that Dawn owns and
        // will recycle. Such a wrapper must never release the underlying texture
        // - the surface does that on present. Deleting it anyway would destroy
        // an image the compositor still holds.
        bool borrowed = false;
        TextureFormat     fmt = TextureFormat::RGBA8Unorm;
        uint32_t texWidth = 0;
        uint32_t texHeight = 0;
        bool renderTarget = false;
        bool readable = false;

        uint32_t width() const override { return texWidth; }
        uint32_t height() const override { return texHeight; }
        bool isRenderTarget() const override { return renderTarget; }
        bool isReadable() const override { return readable; }
    };

    struct DawnShaderModule : ShaderModule {
        wgpu::ShaderModule mod;
        bool ok = false;
        bool valid() const override { return ok && mod != nullptr; }
    };

    struct DawnPipeline : Pipeline {
        wgpu::RenderPipeline pipe;
        wgpu::PipelineLayout layout;

        // The bind group layouts this pipeline expects, by group number. Kept so
        // the pass can build a matching BindGroup at draw time.
        std::vector<wgpu::BindGroupLayout> groupLayouts;

        // How many uniforms each stage declares. Needed to know which groups to
        // bind; a mismatch against the SPIR-V is silent.
        uint32_t vsUniforms = 1;
        uint32_t fsUniforms = 0;

        bool ok = false;

        bool valid() const override { return ok && pipe != nullptr; }
        void bind(Pass* pass) override;
    };

    // One pending uniform write, recorded by pushUniform() and consumed at draw.
    struct PendingUniform {
        uint32_t group = 0;
        uint32_t binding = 0;
        uint32_t offset = 0;
        // The exact byte size of this push. NOT kWholeSize: that reaches the end
        // of the 64 KB ring and exceeds maxUniformBufferBindingSize, which Dawn
        // rejects in validation with no visible error.
        uint32_t size = 0;
        bool     valid = false;
    };

    struct DawnPass : Pass {
        wgpu::CommandEncoder    enc;
        wgpu::RenderPassEncoder rp;

        DawnDevice* device = nullptr;

        // The uniform ring. One buffer for the whole pass; each push appends at
        // an aligned offset and the draw binds that slice.
        wgpu::Buffer uniformBuffer;
        uint32_t     uniformCapacity = 0;
        uint32_t     uniformCursor = 0;

        // Where the vertex and fragment uniforms for the NEXT draw sit.
        //
        // WHY TWO SLOTS AND NOT A LIST: this engine's shaders have at most one
        // uniform buffer per stage. A general list would be more code for a
        // case that does not exist yet; when it does, this becomes a small
        // vector and nothing else changes.
        PendingUniform pendingVs;
        PendingUniform pendingFs;

        DawnPipeline* currentPipeline = nullptr;

        // True when the SEAM opened this pass (beginPass). Then the seam also
        // submits. False when wrapPass wrapped a platform pass.
        bool ownsEncoder = false;
        bool ended = false;

        void setPipeline(Pipeline* pipeline) override;
        void setVertexBuffer(Buffer* buffer) override;
        void setIndexBuffer(Buffer* buffer) override;
        void pushUniform(ShaderStage stage, uint32_t slot,
                         const void* data, uint32_t size) override;
        void drawIndexed(uint32_t indexCount, uint32_t vertexCount) override;
        void draw(uint32_t vertexCount) override;
        void end() override;

        // Bind the recorded uniforms for the current pipeline. Called by both
        // draw paths just before the draw.
        void bindPendingUniforms();
    };

    struct DawnSwapchain : Swapchain {
        DawnDevice* device = nullptr;
        wgpu::Surface surface;
        wgpu::TextureFormat format = wgpu::TextureFormat::BGRA8Unorm;
        uint32_t width = 0;
        uint32_t height = 0;

        // The wrapper for THIS frame's image. Owned by this struct, freed on
        // present() or on the next currentTexture().
        DawnTexture* current = nullptr;

        // Set when the surface reports Outdated/Lost - the swapchain must be
        // reconfigured before the next frame can use it.
        bool needsReconfigure = false;

        Texture* currentTexture() override;
        void present() override;
        void resize(uint32_t w, uint32_t h) override;
    };

    static DawnDevice* gCachedDevice = nullptr;

    // -----------------------------------------------------------------------
    // Device creation
    // -----------------------------------------------------------------------

    Device* createDevice() {
        if (gCachedDevice != nullptr) return gCachedDevice;

        // ---- INSTANCE ----
        //
        // Two instance features are required:
        //   ShaderSourceSPIRV — accept PRECOMPILED SPIR-V, not just WGSL text.
        //     This is what lets the engine feed Dawn the same Slang output it
        //     feeds SDL, with no shader rewrite.
        //   TimedWaitAny — lets WaitAny take a finite timeout. Without it,
        //     waiting fails with "Timeout waits are either not enabled or not
        //     supported".
        static const wgpu::InstanceFeatureName kFeatures[] = {
            wgpu::InstanceFeatureName::TimedWaitAny,
            wgpu::InstanceFeatureName::ShaderSourceSPIRV,
        };

        wgpu::InstanceDescriptor instanceDesc = {};
        instanceDesc.requiredFeatureCount = 2;
        instanceDesc.requiredFeatures = kFeatures;

        wgpu::Instance instance = wgpu::CreateInstance(&instanceDesc);
        if (instance == nullptr) {
            Prime::log("GPU", "Dawn", "Instance creation failed");
            return nullptr;
        }

        // ---- ADAPTER ----
        //
        // Async. The callback is delivered on Dawn's own event loop, so the
        // caller pumps ProcessEvents until it fires.
        struct RequestState {
            bool done = false;
            wgpu::RequestAdapterStatus adapterStatus = wgpu::RequestAdapterStatus::Success;
            wgpu::RequestDeviceStatus  deviceStatus  = wgpu::RequestDeviceStatus::Success;
            wgpu::Adapter adapter;
            wgpu::Device  device;
            char message[512] = {};
        };

        RequestState adapterState;
        wgpu::RequestAdapterOptions adapterOpts = {};
        adapterOpts.powerPreference = wgpu::PowerPreference::HighPerformance;

        instance.RequestAdapter(
            &adapterOpts,
            wgpu::CallbackMode::AllowProcessEvents,
            [](wgpu::RequestAdapterStatus status, wgpu::Adapter adapter,
               wgpu::StringView message, RequestState* st) {
                st->adapterStatus = status;
                st->adapter = adapter;
                // StringView is NOT null-terminated; copy its explicit length.
                if (message.data != nullptr && message.length > 0) {
                    std::snprintf(st->message, sizeof(st->message), "%.*s",
                                  (int)message.length, message.data);
                }
                st->done = true;
            },
            &adapterState);

        while (!adapterState.done) {
            instance.ProcessEvents();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }

        if (adapterState.adapterStatus != wgpu::RequestAdapterStatus::Success ||
            adapterState.adapter == nullptr) {
            Prime::log("GPU", "Dawn", "No adapter: %s", adapterState.message);
            return nullptr;
        }

        // ---- DEVICE ----
        RequestState deviceState;
        wgpu::DeviceDescriptor deviceDesc = {};

        // ---- UNCAGED ERRORS ----
        //
        // By default WebGPU reports validation failures to a log nobody reads,
        // and the draw simply does nothing. This callback turns that silence
        // into a printed line.
        //
        // IT MUST BE SET HERE, ON THE DESCRIPTOR. There is no method on Device to
        // add it afterwards - the hook exists only at creation.
        deviceDesc.SetUncapturedErrorCallback(
            [](const wgpu::Device&, wgpu::ErrorType type, wgpu::StringView message) {
                std::printf("[DAWN ERROR] type=%d: %.*s\n",
                            (int)type, (int)message.length, message.data);
                std::fflush(stdout);
            });

        adapterState.adapter.RequestDevice(
            &deviceDesc,
            wgpu::CallbackMode::AllowProcessEvents,
            [](wgpu::RequestDeviceStatus status, wgpu::Device device,
               wgpu::StringView message, RequestState* st) {
                st->deviceStatus = status;
                st->device = device;
                if (message.data != nullptr && message.length > 0) {
                    std::snprintf(st->message, sizeof(st->message), "%.*s",
                                  (int)message.length, message.data);
                }
                st->done = true;
            },
            &deviceState);

        while (!deviceState.done) {
            instance.ProcessEvents();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }

        if (deviceState.deviceStatus != wgpu::RequestDeviceStatus::Success ||
            deviceState.device == nullptr) {
            Prime::log("GPU", "Dawn", "No device: %s", deviceState.message);
            return nullptr;
        }

        auto* d = new DawnDevice();
        d->instance = instance;
        d->adapter  = adapterState.adapter;
        d->device   = deviceState.device;
        d->queue    = d->device.GetQueue();
        d->ok       = true;

        // The alignment the driver demands for uniform buffer offsets.
        //
        // WHY READ IT RATHER THAN ASSUME 256: getting it wrong does not error.
        // The bind group is created, the draw issues, and the shader reads
        // garbage. Reading the limit is the only honest way.
        wgpu::Limits limits = {};
        d->device.GetLimits(&limits);
        d->uniformAlignment = limits.minUniformBufferOffsetAlignment;
        if (d->uniformAlignment == 0) d->uniformAlignment = 256;

        Prime::log("GPU", "Dawn", "Device ready (uniform alignment %u)",
                   d->uniformAlignment);

        gCachedDevice = d;
        return d;
    }

    void destroyDevice(Device* device) {
        if (device == nullptr) return;
        auto* d = static_cast<DawnDevice*>(device);

        // Let in-flight work finish before tearing anything down. Without this,
        // destroying while a submit is pending is a use-after-free inside Dawn.
        if (d->device != nullptr) d->device.Tick();

        if (gCachedDevice == d) gCachedDevice = nullptr;
        delete d;
    }

    // -----------------------------------------------------------------------
    // Buffer
    // -----------------------------------------------------------------------

    Buffer* createBuffer(Device* device, BufferUsage usage,
                         const void* data, uint32_t size) {
        auto* d = static_cast<DawnDevice*>(device);
        if (d == nullptr || !d->ok || size == 0) return nullptr;

        wgpu::BufferDescriptor desc = {};
        desc.usage = (usage == BufferUsage::Vertex)
                         ? wgpu::BufferUsage::Vertex
                         : wgpu::BufferUsage::Index;
        // CopyDst is what allows Queue::WriteBuffer to fill it.
        desc.usage |= wgpu::BufferUsage::CopyDst;
        desc.size  = size;
        desc.mappedAtCreation = false;

        wgpu::Buffer buf = d->device.CreateBuffer(&desc);
        if (buf == nullptr) {
            Prime::log("GPU", "Dawn", "Buffer creation failed");
            return nullptr;
        }

        // NO STAGING. This is the whole difference from the SDL backend: one
        // call writes CPU bytes straight into GPU memory. SDL needs a transfer
        // buffer, a copy pass, map/memcpy/unmap and a submit to do the same
        // thing - all of which live inside GPU_SDL.cpp, never here.
        if (data != nullptr) {
            d->queue.WriteBuffer(buf, 0, data, size);
        }

        auto* b = new DawnBuffer();
        b->buf = buf;
        b->byteSize = size;
        return b;
    }

    void destroyBuffer(Device* device, Buffer* buffer) {
        (void)device;
        delete static_cast<DawnBuffer*>(buffer);
        // The wgpu::Buffer handle is refcounted by the C++ wrapper, so letting
        // the struct go releases it.
    }

    // -----------------------------------------------------------------------
    // Texture
    // -----------------------------------------------------------------------

    Texture* createTexture(Device* device, uint32_t width, uint32_t height,
                           TextureFormat format, bool renderTarget, bool readable) {
        auto* d = static_cast<DawnDevice*>(device);
        if (d == nullptr || !d->ok) return nullptr;

        wgpu::TextureDescriptor desc = {};
        desc.dimension = wgpu::TextureDimension::e2D;
        desc.size = { width, height, 1 };
        desc.format = toDawn(format);
        desc.mipLevelCount = 1;
        desc.sampleCount = 1;

        wgpu::TextureUsage usage = wgpu::TextureUsage::None;
        if (format == TextureFormat::D32Float) {
            usage = wgpu::TextureUsage::RenderAttachment;
        } else {
            if (renderTarget) usage |= wgpu::TextureUsage::RenderAttachment;
            if (readable) {
                // Readback needs CopySrc: the texture is copied into a buffer,
                // and the buffer is then mapped.
                usage |= wgpu::TextureUsage::CopySrc;
                usage |= wgpu::TextureUsage::TextureBinding;
            }
        }
        desc.usage = usage;

        wgpu::Texture tex = d->device.CreateTexture(&desc);
        if (tex == nullptr) {
            Prime::log("GPU", "Dawn", "Texture creation failed");
            return nullptr;
        }

        auto* t = new DawnTexture();
        t->tex = tex;
        t->view = tex.CreateView(nullptr);
        t->fmt = format;
        t->texWidth = width;
        t->texHeight = height;
        t->renderTarget = renderTarget;
        t->readable = readable;
        return t;
    }

    void destroyTexture(Device* device, Texture* texture) {
        (void)device;
        auto* t = static_cast<DawnTexture*>(texture);
        if (t == nullptr) return;

        // A borrowed wrapper is just a view onto a swapchain image. Dropping the
        // struct releases our references; the image itself belongs to the
        // surface and must NOT be destroyed here.
        if (t->borrowed) {
            t->view = nullptr;
            t->tex = nullptr;
        }
        delete t;
    }

    // -----------------------------------------------------------------------
    // ShaderModule
    // -----------------------------------------------------------------------

    ShaderModule* createShaderModule(Device* device,
                                     const unsigned char* spirv, size_t size,
                                     ShaderStage stage, const char* debugName) {
        auto* d = static_cast<DawnDevice*>(device);
        if (d == nullptr || !d->ok || spirv == nullptr || size == 0) return nullptr;

        // ---- THE WORDS TRAP ----
        //
        // codeSize is counted in uint32_t WORDS, not bytes. Dawn's own source
        // says so: "The application must ensure that `code` points at `codeSize`
        // uint32_ts." Passing a byte count makes Dawn read half as many words as
        // exist, the module fails to parse, and the pipeline silently never
        // draws. SPIR-V is always a whole number of words, so the division is
        // exact.
        wgpu::DawnShaderSourceSPIRV spirvDesc;
        spirvDesc.codeSize = size / 4;
        spirvDesc.code = reinterpret_cast<const uint32_t*>(spirv);

        wgpu::ShaderModuleDescriptor desc = {};
        desc.nextInChain = &spirvDesc;

        wgpu::ShaderModule mod = d->device.CreateShaderModule(&desc);
        if (mod == nullptr) {
            Prime::log("GPU", debugName, "Shader module creation failed");
            return nullptr;
        }

        // ASK THE COMPILER whether it accepted the module.
        //
        // WebGPU reports shader errors asynchronously and, by default, only to
        // a log. A module can come back non-null and still be broken. This check
        // turns a silent failure into a named one.
        struct CompileState {
            bool done = false;
            bool failed = false;
            char message[512] = {};
        } compileState;

        mod.GetCompilationInfo(
            wgpu::CallbackMode::AllowProcessEvents,
            [](wgpu::CompilationInfoRequestStatus status,
               wgpu::CompilationInfo const* info, CompileState* st) {
                if (status != wgpu::CompilationInfoRequestStatus::Success || info == nullptr) {
                    st->failed = true;
                    std::snprintf(st->message, sizeof(st->message), "compilation info unavailable");
                    st->done = true;
                    return;
                }
                for (size_t i = 0; i < info->messageCount; ++i) {
                    const wgpu::CompilationMessage& m = info->messages[i];
                    if (m.type == wgpu::CompilationMessageType::Error) {
                        st->failed = true;
                        std::snprintf(st->message, sizeof(st->message), "%.*s",
                                      (int)m.message.length, m.message.data);
                    }
                }
                st->done = true;
            },
            &compileState);

        while (!compileState.done) {
            d->instance.ProcessEvents();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }

        if (compileState.failed) {
            Prime::log("GPU", debugName, "Shader error: %s", compileState.message);
            return nullptr;
        }

        auto* m = new DawnShaderModule();
        m->mod = mod;
        m->ok = true;
        return m;
    }

    void destroyShaderModule(Device* device, ShaderModule* module) {
        (void)device;
        delete static_cast<DawnShaderModule*>(module);
    }

    // -----------------------------------------------------------------------
    // Pipeline
    // -----------------------------------------------------------------------

    Pipeline* createPipeline(Device* device, const PipelineDesc& desc) {
        auto* d = static_cast<DawnDevice*>(device);
        if (d == nullptr || !d->ok) return nullptr;

        auto* vs = static_cast<DawnShaderModule*>(const_cast<ShaderModule*>(desc.vertexShader));
        auto* fs = static_cast<DawnShaderModule*>(const_cast<ShaderModule*>(desc.fragmentShader));
        if (vs == nullptr || fs == nullptr) return nullptr;

        // ---- BIND GROUP LAYOUTS ----
        //
        // Slang emits [[vk::binding(0,1)]] and [[vk::binding(0,3)]] — descriptor
        // sets 1 and 3. Dawn maps descriptor set N to BIND GROUP N, so the
        // engine's existing shaders work unchanged. Groups 0 and 2 are declared
        // EMPTY because a PipelineLayout is indexed by group number and the array
        // must be contiguous: a shader using group 3 needs groups 0..3 to exist.
        //
        // Each uniform binding gets hasDynamicOffset = true, which is what lets
        // one buffer serve every draw in the pass by varying the offset.
        auto makeGroup = [&](uint32_t uniformCount) -> wgpu::BindGroupLayout {
            if (uniformCount == 0) {
                wgpu::BindGroupLayoutDescriptor empty = {};
                empty.entryCount = 0;
                empty.entries = nullptr;
                return d->device.CreateBindGroupLayout(&empty);
            }

            std::vector<wgpu::BindGroupLayoutEntry> entries(uniformCount);
            for (uint32_t i = 0; i < uniformCount; ++i) {
                entries[i] = {};
                entries[i].binding = i;
                entries[i].visibility = wgpu::ShaderStage::Vertex | wgpu::ShaderStage::Fragment;
                entries[i].buffer = {};
                entries[i].buffer.type = wgpu::BufferBindingType::Uniform;
                entries[i].buffer.hasDynamicOffset = true;
                entries[i].buffer.minBindingSize = 0;
            }

            wgpu::BindGroupLayoutDescriptor bl = {};
            bl.entryCount = entries.size();
            bl.entries = entries.data();
            return d->device.CreateBindGroupLayout(&bl);
        };

        // Groups 0 and 2 are never used by this engine's shaders but must exist.
        wgpu::BindGroupLayout g0 = makeGroup(0);
        wgpu::BindGroupLayout g1 = makeGroup(desc.vertexUniforms > 0 ? desc.vertexUniforms : 0);
        wgpu::BindGroupLayout g2 = makeGroup(0);
        wgpu::BindGroupLayout g3 = makeGroup(desc.fragmentUniforms > 0 ? desc.fragmentUniforms : 0);

        wgpu::BindGroupLayout groupLayouts[4] = { g0, g1, g2, g3 };

        wgpu::PipelineLayoutDescriptor pl = {};
        pl.bindGroupLayoutCount = 4;
        pl.bindGroupLayouts = groupLayouts;
        wgpu::PipelineLayout layout = d->device.CreatePipelineLayout(&pl);
        if (layout == nullptr) {
            Prime::log("GPU", desc.debugName, "Pipeline layout failed");
            return nullptr;
        }

        // ---- VERTEX LAYOUT ----
        //
        // Count 0 means "no vertex buffer": every vertex comes from the vertex
        // index in the shader. The gizmo does that.
        //
        // The attribute list is derived from the count, exactly as in the SDL
        // backend. The engine has one vertex format (position/normal/uv).
        // DESIGNATED INITIALIZERS, deliberately. VertexAttribute's first field is
        // `nextInChain`, so a positional brace-init would put the FORMAT there and
        // fail to compile - and a partial match would silently misdescribe the
        // layout. Naming each field makes order irrelevant.
        static const wgpu::VertexAttribute kMeshAttributes[] = {
            { .format = wgpu::VertexFormat::Float32x3, .offset = 0,  .shaderLocation = 0 },
            { .format = wgpu::VertexFormat::Float32x3, .offset = 12, .shaderLocation = 1 },
            { .format = wgpu::VertexFormat::Float32x2, .offset = 24, .shaderLocation = 2 },
        };

        wgpu::VertexBufferLayout vertexBuffer = {};
        vertexBuffer.stepMode = wgpu::VertexStepMode::Vertex;
        vertexBuffer.arrayStride = desc.vertexStride;
        vertexBuffer.attributeCount = desc.vertexAttributeCount;
        vertexBuffer.attributes = kMeshAttributes;

        wgpu::VertexState vertexState = {};
        vertexState.module = vs->mod;
        vertexState.entryPoint = "main";
        if (desc.vertexAttributeCount > 0) {
            vertexState.bufferCount = 1;
            vertexState.buffers = &vertexBuffer;
        } else {
            vertexState.bufferCount = 0;
            vertexState.buffers = nullptr;
        }

        // ---- FRAGMENT STATE ----
        wgpu::ColorTargetState colorTarget = {};
        colorTarget.format = toDawn(desc.colorFormat);
        colorTarget.blend = nullptr;          // opaque
        colorTarget.writeMask = wgpu::ColorWriteMask::All;

        wgpu::FragmentState fragmentState = {};
        fragmentState.module = fs->mod;
        fragmentState.entryPoint = "main";
        if (desc.hasColorTarget) {
            fragmentState.targetCount = 1;
            fragmentState.targets = &colorTarget;
        } else {
            fragmentState.targetCount = 0;
            fragmentState.targets = nullptr;
        }

        // ---- DEPTH ----
        wgpu::DepthStencilState depthState = {};
        depthState.format = toDawn(desc.depthFormat);
        depthState.depthWriteEnabled = desc.depthWrite;
        depthState.depthCompare = wgpu::CompareFunction::Less;

        // ---- PRIMITIVE ----
        wgpu::PrimitiveState primitive = {};
        primitive.topology = toDawn(desc.primitive);
        primitive.frontFace = wgpu::FrontFace::CCW;
        primitive.cullMode = wgpu::CullMode::None;   // matches the SDL backend

        wgpu::RenderPipelineDescriptor rp = {};
        rp.layout = layout;
        rp.vertex = vertexState;
        rp.primitive = primitive;
        rp.depthStencil = desc.hasDepthTarget ? &depthState : nullptr;
        rp.fragment = &fragmentState;
        rp.multisample.count = 1;

        wgpu::RenderPipeline pipe = d->device.CreateRenderPipeline(&rp);
        if (pipe == nullptr) {
            Prime::log("GPU", desc.debugName, "Pipeline failed");
            return nullptr;
        }

        auto* p = new DawnPipeline();
        p->pipe = pipe;
        p->layout = layout;
        p->groupLayouts = { g0, g1, g2, g3 };
        p->vsUniforms = desc.vertexUniforms;
        p->fsUniforms = desc.fragmentUniforms;
        p->ok = true;

        Prime::log("GPU", desc.debugName, "Pipeline built");
        return p;
    }

    void destroyPipeline(Device* device, Pipeline* pipeline) {
        (void)device;
        delete static_cast<DawnPipeline*>(pipeline);
    }

    // -----------------------------------------------------------------------
    // Pipeline::bind
    // -----------------------------------------------------------------------

    void DawnPipeline::bind(Pass* pass) {
        auto* p = static_cast<DawnPass*>(pass);
        if (p == nullptr || p->rp == nullptr) return;
        p->rp.SetPipeline(pipe);
        p->currentPipeline = this;
    }

    // -----------------------------------------------------------------------
    // Pass
    // -----------------------------------------------------------------------

    Pass* wrapPass(Device* device, void* backendPass, void* backendCommandBuffer) {
        (void)device; (void)backendPass; (void)backendCommandBuffer;

        // The window's frame pass is opened by the SDL platform layer. Dawn has
        // no way to adopt an SDL render pass, so this backend cannot wrap one.
        //
        // That is not a gap in the seam: it is a consequence of Step 2's scope,
        // which proves Dawn OFFSCREEN. Surfaces and swapchains are the next step,
        // and they replace the platform's pass entirely rather than wrapping it.
        Prime::log("GPU", "Dawn", "wrapPass is not supported (offscreen only)");
        return nullptr;
    }

    void releasePass(Pass* pass) {
        auto* p = static_cast<DawnPass*>(pass);
        if (p == nullptr) return;
        p->rp = nullptr;
        delete p;
    }

    Pass* beginPass(Device* device, Texture* colorTarget, Texture* depthTarget) {
        auto* d = static_cast<DawnDevice*>(device);
        if (d == nullptr || !d->ok) return nullptr;

        auto* c   = static_cast<DawnTexture*>(colorTarget);
        auto* dep = static_cast<DawnTexture*>(depthTarget);

        wgpu::CommandEncoderDescriptor encDesc = {};
        wgpu::CommandEncoder enc = d->device.CreateCommandEncoder(&encDesc);
        if (enc == nullptr) {
            Prime::log("GPU", "Dawn", "beginPass: no encoder");
            return nullptr;
        }

        // ---- THE UNIFORM RING ----
        //
        // One buffer for the whole pass. Each pushUniform appends at an aligned
        // offset; each draw binds its own slice with a dynamic offset.
        //
        // WHY 64 KB: a pass holds a handful of draws and each push is at most a
        // few hundred bytes. 64 KB is far more than needed and costs nothing.
        const uint32_t kUniformCapacity = 64 * 1024;
        wgpu::BufferDescriptor ub = {};
        ub.usage = wgpu::BufferUsage::Uniform | wgpu::BufferUsage::CopyDst;
        ub.size  = kUniformCapacity;
        wgpu::Buffer uniformBuffer = d->device.CreateBuffer(&ub);

        wgpu::RenderPassColorAttachment colorAttachment = {};
        bool hasColor = (c != nullptr && c->view != nullptr);
        if (hasColor) {
            colorAttachment.view = c->view;
            colorAttachment.loadOp = wgpu::LoadOp::Clear;
            colorAttachment.storeOp = wgpu::StoreOp::Store;
            colorAttachment.clearValue = { 0.0, 0.0, 0.0, 1.0 };
        }

        wgpu::RenderPassDepthStencilAttachment depthAttachment = {};
        bool hasDepth = (dep != nullptr && dep->view != nullptr);
        if (hasDepth) {
            depthAttachment.view = dep->view;
            depthAttachment.depthLoadOp = wgpu::LoadOp::Clear;
            depthAttachment.depthStoreOp = wgpu::StoreOp::Store;
            depthAttachment.depthClearValue = 1.0f;
            depthAttachment.depthReadOnly = false;
        }

        wgpu::RenderPassDescriptor rpDesc = {};
        rpDesc.colorAttachmentCount = hasColor ? 1 : 0;
        rpDesc.colorAttachments = hasColor ? &colorAttachment : nullptr;
        rpDesc.depthStencilAttachment = hasDepth ? &depthAttachment : nullptr;

        wgpu::RenderPassEncoder rp = enc.BeginRenderPass(&rpDesc);
        if (rp == nullptr) {
            Prime::log("GPU", "Dawn", "beginPass failed");
            return nullptr;
        }

        auto* p = new DawnPass();
        p->enc = enc;
        p->rp = rp;
        p->device = d;
        p->uniformBuffer = uniformBuffer;
        p->uniformCapacity = kUniformCapacity;
        p->uniformCursor = 0;
        p->ownsEncoder = true;
        return p;
    }

    void DawnPass::setPipeline(Pipeline* pipeline) {
        if (pipeline == nullptr) return;
        pipeline->bind(this);
    }

    void DawnPass::setVertexBuffer(Buffer* buffer) {
        auto* b = static_cast<DawnBuffer*>(buffer);
        if (b == nullptr || rp == nullptr || b->buf == nullptr) return;
        rp.SetVertexBuffer(0, b->buf);
    }

    void DawnPass::setIndexBuffer(Buffer* buffer) {
        auto* b = static_cast<DawnBuffer*>(buffer);
        if (b == nullptr || rp == nullptr || b->buf == nullptr) return;
        rp.SetIndexBuffer(b->buf, wgpu::IndexFormat::Uint32);
    }

    void DawnPass::pushUniform(ShaderStage stage, uint32_t slot,
                               const void* data, uint32_t size) {
        if (rp == nullptr || data == nullptr || size == 0) return;

        // Align the cursor. A misaligned offset does not error: the bind group
        // is created and the shader reads whatever is at that address.
        uint32_t offset = alignTo(uniformCursor, device->uniformAlignment);

        if (offset + size > uniformCapacity) {
            Prime::log("GPU", "Dawn", "Uniform ring exhausted (%u + %u > %u)",
                       offset, size, uniformCapacity);
            return;
        }

        // Queue::WriteBuffer writes CPU bytes straight into GPU memory. No
        // staging buffer, no copy pass - the asymmetry the seam hides.
        device->queue.WriteBuffer(uniformBuffer, offset, data, size);
        uniformCursor = offset + size;

        // Group number comes from the descriptor set Slang emitted:
        //   vertex   -> set 1  -> bind group 1
        //   fragment -> set 3  -> bind group 3
        //
        // `slot` is the binding WITHIN that group, which is
        // [[vk::binding(N, ...)]]'s first argument. That distinction cost hours
        // in the SDL backend; it is the same distinction here.
        PendingUniform& target = (stage == ShaderStage::Vertex) ? pendingVs : pendingFs;
        target.group = (stage == ShaderStage::Vertex) ? 1u : 3u;
        target.binding = slot;
        target.offset = offset;
        target.size = size;
        target.valid = true;
    }

    void DawnPass::bindPendingUniforms() {
        if (currentPipeline == nullptr || rp == nullptr) return;

        // Build one bind group per pending uniform and bind it with the dynamic
        // offset recorded at push time.
        //
        // CREATING A BIND GROUP PER DRAW IS NOT FREE. A real implementation
        // caches these per pipeline and only varies the offset. For Step 2 the
        // goal is correctness with the fewest moving parts, so this is
        // deliberately simple - and the comment is here so it is not mistaken
        // for a finished design.
        auto bindOne = [&](const PendingUniform& pu) {
            if (!pu.valid) return;
            if (pu.group >= currentPipeline->groupLayouts.size()) return;

            // ---- ONLY BIND A GROUP THIS PIPELINE ACTUALLY DECLARES ----
            //
            // A pipeline can legitimately declare ZERO uniforms in a stage - the
            // light gizmo's fragment shader reads nothing at all, so its group 3
            // layout has no entries. Binding an entry to that group is a
            // validation error: "binding index 0 not present in the bind group
            // layout", and it invalidates the whole command buffer.
            //
            // This is the STALE-PUSH trap. Mesh::draw() pushes a fragment uniform
            // for shading; the gizmo then draws without pushing one, but the
            // previous push was still pending, so the gizmo tried to bind a
            // fragment uniform its layout does not have.
            //
            // Group 1 is the vertex stage, group 3 the fragment stage (the
            // descriptor sets Slang emits). Checking the pipeline's own declared
            // counts is precise and does not depend on call ordering.
            const bool isVertexGroup = (pu.group == 1u);
            const uint32_t declared = isVertexGroup ? currentPipeline->vsUniforms
                                                    : currentPipeline->fsUniforms;
            if (declared == 0) return;

            wgpu::BindGroupEntry entry = {};
            entry.binding = pu.binding;
            entry.buffer = uniformBuffer;
            // entry.offset is the BASE; the dynamic offset is added to it at
            // bind time. entry.size is the slice length, and must stay within
            // maxUniformBufferBindingSize.
            entry.offset = 0;
            entry.size = pu.size;

            wgpu::BindGroupDescriptor bg = {};
            bg.layout = currentPipeline->groupLayouts[pu.group];
            bg.entryCount = 1;
            bg.entries = &entry;

            wgpu::BindGroup group = device->device.CreateBindGroup(&bg);
            if (group == nullptr) {
                Prime::log("GPU","Dawn","bind group NULL (group %u binding %u size %u)",
                           pu.group, pu.binding, pu.size);
                return;
            }

            uint32_t dynamicOffset = pu.offset;
            rp.SetBindGroup(pu.group, group, 1, &dynamicOffset);
        };

        bindOne(pendingVs);
        bindOne(pendingFs);

        // CONSUME the pushes. A draw's uniforms belong to that draw only; leaving
        // them pending lets a later draw silently reuse data it never pushed -
        // which is how the gizmo ended up trying to bind a fragment uniform.
        pendingVs.valid = false;
        pendingFs.valid = false;
    }

    void DawnPass::drawIndexed(uint32_t indexCount, uint32_t vertexCount) {
        (void)vertexCount;   // WebGPU does not need it here
        if (rp == nullptr || indexCount == 0) return;
        bindPendingUniforms();
        rp.DrawIndexed(indexCount);
    }

    void DawnPass::draw(uint32_t vertexCount) {
        if (rp == nullptr || vertexCount == 0) return;
        bindPendingUniforms();
        rp.Draw(vertexCount);
    }

    void DawnPass::end() {
        if (rp == nullptr || ended) return;

        rp.End();
        rp = nullptr;
        ended = true;

        // A seam-opened pass owns its encoder, so finishing and submitting is
        // part of ending it.
        if (ownsEncoder && enc != nullptr) {
            wgpu::CommandBuffer commands = enc.Finish();
            enc = nullptr;
            ownsEncoder = false;
            if (commands != nullptr) {
                device->queue.Submit(1, &commands);
            }
        }
    }


    // -----------------------------------------------------------------------
    // Swapchain
    // -----------------------------------------------------------------------

    Swapchain* createSwapchain(Device* device, NativeWindowKind kind,
                               void* nativeDisplay, void* nativeSurface) {
        auto* d = static_cast<DawnDevice*>(device);
        if (d == nullptr || !d->ok) return nullptr;

        if (nativeDisplay == nullptr || nativeSurface == nullptr) {
            Prime::log("GPU", "Dawn", "createSwapchain: null native handles");
            return nullptr;
        }

        // ---- BUILD THE SURFACE ----
        //
        // Dawn needs to know WHICH window system the handles came from. An X11
        // window is a Display* plus an integer id; a Wayland surface is a
        // wl_display* plus a wl_surface*. Guessing wrong fails with
        // "Unsupported sType" rather than anything useful.
        //
        // NOTE: this Dawn build has X11 support only. A Wayland kind here will
        // fail unless Dawn was rebuilt with the `wayland` vcpkg feature.
        wgpu::SurfaceDescriptor surfaceDesc = {};

        wgpu::SurfaceSourceXlibWindow xlibDesc;
        wgpu::SurfaceSourceWaylandSurface waylandDesc;

        if (kind == NativeWindowKind::Xlib) {
            xlibDesc.display = nativeDisplay;
            xlibDesc.window = (uint64_t)(uintptr_t)nativeSurface;
            surfaceDesc.nextInChain = &xlibDesc;
        } else {
            waylandDesc.display = nativeDisplay;
            waylandDesc.surface = nativeSurface;
            surfaceDesc.nextInChain = &waylandDesc;
        }

        wgpu::Surface surface = d->instance.CreateSurface(&surfaceDesc);
        if (surface == nullptr) {
            Prime::log("GPU", "Dawn", "createSwapchain: surface creation failed");
            return nullptr;
        }

        // ---- PICK A FORMAT ----
        //
        // The surface decides which formats it supports; the engine must not
        // assume BGRA. Ask, then prefer BGRA8 (what the SDL backend uses) and
        // fall back to whatever is first.
        wgpu::SurfaceCapabilities caps = {};
        if (surface.GetCapabilities(d->adapter, &caps) != wgpu::Status::Success ||
            caps.formatCount == 0) {
            Prime::log("GPU", "Dawn", "createSwapchain: no surface formats");
            return nullptr;
        }

        wgpu::TextureFormat chosen = caps.formats[0];
        for (size_t i = 0; i < caps.formatCount; ++i) {
            if (caps.formats[i] == wgpu::TextureFormat::BGRA8Unorm) {
                chosen = caps.formats[i];
                break;
            }
        }

        auto* sc = new DawnSwapchain();
        sc->device = d;
        sc->surface = surface;
        sc->format = chosen;
        sc->width = 0;
        sc->height = 0;

        Prime::log("GPU", "Dawn", "Swapchain created (format %d, %zu formats available)",
                   (int)chosen, caps.formatCount);
        return sc;
    }

    void destroySwapchain(Swapchain* swapchain) {
        auto* sc = static_cast<DawnSwapchain*>(swapchain);
        if (sc == nullptr) return;

        if (sc->current != nullptr) {
            Dawn::destroyTexture(sc->device, sc->current);
            sc->current = nullptr;
        }
        if (sc->surface != nullptr) {
            sc->surface.Unconfigure();
        }
        delete sc;
    }

    Texture* DawnSwapchain::currentTexture() {
        if (device == nullptr || surface == nullptr) return nullptr;

        // Free last frame's wrapper first: the image it pointed at has been
        // recycled by the surface.
        if (current != nullptr) {
            Dawn::destroyTexture(device, current);
            current = nullptr;
        }

        // ---- ACQUIRE THIS FRAME'S IMAGE ----
        wgpu::SurfaceTexture surfaceTexture = {};
        surface.GetCurrentTexture(&surfaceTexture);

        // THREE outcomes matter, and two of them are NOT errors:
        //   SuccessOptimal / SuccessSuboptimal -> draw
        //   Outdated / Lost -> the swapchain must be reconfigured; skip the
        //                      frame rather than drawing into a dead image
        //   Timeout / Error -> skip the frame
        //
        // Treating Outdated as fatal is a classic mistake: it happens routinely
        // on resize, and recovering means reconfigure-then-retry.
        switch (surfaceTexture.status) {
            case wgpu::SurfaceGetCurrentTextureStatus::SuccessOptimal:
            case wgpu::SurfaceGetCurrentTextureStatus::SuccessSuboptimal:
                break;

            case wgpu::SurfaceGetCurrentTextureStatus::Outdated:
            case wgpu::SurfaceGetCurrentTextureStatus::Lost:
                needsReconfigure = true;
                return nullptr;

            default:
                return nullptr;
        }

        if (surfaceTexture.texture == nullptr) return nullptr;

        // ---- WRAP IT AS A SEAM TEXTURE ----
        //
        // `borrowed` is the important part: the surface owns this image and
        // recycles it. Our wrapper must never destroy it.
        auto* t = new DawnTexture();
        t->tex = surfaceTexture.texture;
        t->view = surfaceTexture.texture.CreateView(nullptr);
        t->fmt = (format == wgpu::TextureFormat::BGRA8Unorm)
                     ? TextureFormat::BGRA8Unorm
                     : TextureFormat::RGBA8Unorm;
        t->texWidth = width;
        t->texHeight = height;
        t->renderTarget = true;
        t->readable = false;      // a swapchain image cannot be read back
        t->borrowed = true;

        current = t;
        return t;
    }

    void DawnSwapchain::present() {
        if (surface == nullptr) return;

        // Present AFTER the pass has ended. Handing the compositor a frame
        // mid-pass gives it a half-drawn image.
        surface.Present();

        // Drop the wrapper: the image is now the compositor's.
        if (current != nullptr) {
            Dawn::destroyTexture(device, current);
            current = nullptr;
        }
    }

    void DawnSwapchain::resize(uint32_t w, uint32_t h) {
        if (surface == nullptr || w == 0 || h == 0) return;
        width = w;
        height = h;
        needsReconfigure = false;

        wgpu::SurfaceConfiguration cfg = {};
        cfg.device = device->device;
        cfg.format = format;
        cfg.usage = wgpu::TextureUsage::RenderAttachment;
        cfg.width = w;
        cfg.height = h;
        cfg.presentMode = wgpu::PresentMode::Fifo;
        cfg.alphaMode = wgpu::CompositeAlphaMode::Auto;

        surface.Configure(&cfg);
    }

    // -----------------------------------------------------------------------
    // Reading a texture back
    // -----------------------------------------------------------------------

    bool readTexture(Device* device, Texture* texture, void* out, uint32_t outSize) {
        auto* d = static_cast<DawnDevice*>(device);
        auto* t = static_cast<DawnTexture*>(texture);
        if (d == nullptr || !d->ok) return false;
        if (t == nullptr || out == nullptr) return false;
        if (!t->readable) {
            Prime::log("GPU", "Dawn", "readTexture: texture is not readable");
            return false;
        }

        uint32_t tightRow = t->texWidth * 4;
        uint32_t bytes = tightRow * t->texHeight;
        if (outSize < bytes) {
            Prime::log("GPU", "Dawn", "readTexture: output buffer too small");
            return false;
        }

        // ---- bytesPerRow MUST BE 256-ALIGNED ----
        //
        // WebGPU requires the copy's row stride to be a multiple of 256. A
        // width whose row is already a multiple (256, 512, 1024) hides the rule
        // completely; any other width produces garbage rows without an error.
        // So the buffer is padded and the rows are de-padded after mapping.
        uint32_t alignedRow = alignTo(tightRow, 256);
        uint32_t paddedBytes = alignedRow * t->texHeight;

        wgpu::BufferDescriptor bd = {};
        bd.usage = wgpu::BufferUsage::MapRead | wgpu::BufferUsage::CopyDst;
        bd.size  = paddedBytes;
        wgpu::Buffer readback = d->device.CreateBuffer(&bd);
        if (readback == nullptr) {
            Prime::log("GPU", "Dawn", "readTexture: readback buffer failed");
            return false;
        }

        wgpu::CommandEncoderDescriptor ed = {};
        wgpu::CommandEncoder enc = d->device.CreateCommandEncoder(&ed);

        wgpu::TexelCopyTextureInfo src = {};
        src.texture = t->tex;
        src.mipLevel = 0;
        src.origin = { 0, 0, 0 };
        src.aspect = wgpu::TextureAspect::All;

        wgpu::TexelCopyBufferInfo dst = {};
        dst.buffer = readback;
        dst.layout.offset = 0;
        dst.layout.bytesPerRow = alignedRow;
        dst.layout.rowsPerImage = t->texHeight;

        wgpu::Extent3D copySize = { t->texWidth, t->texHeight, 1 };
        enc.CopyTextureToBuffer(&src, &dst, &copySize);

        wgpu::CommandBuffer commands = enc.Finish();
        if (commands == nullptr) return false;
        d->queue.Submit(1, &commands);

        // ---- MAP AND READ ----
        //
        // MapAsync is async; pump ProcessEvents until the callback fires.
        struct MapState {
            bool done = false;
            wgpu::MapAsyncStatus status = wgpu::MapAsyncStatus::Error;
            char message[256] = {};
        } mapState;

        readback.MapAsync(
            wgpu::MapMode::Read, 0, paddedBytes,
            wgpu::CallbackMode::AllowProcessEvents,
            [](wgpu::MapAsyncStatus status, wgpu::StringView message, MapState* st) {
                st->status = status;
                if (message.data != nullptr && message.length > 0) {
                    std::snprintf(st->message, sizeof(st->message), "%.*s",
                                  (int)message.length, message.data);
                }
                st->done = true;
            },
            &mapState);

        while (!mapState.done) {
            d->instance.ProcessEvents();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }

        // MapAsyncStatus::Success is 1, NOT 0. Comparing against 0 makes a
        // WORKING map look broken.
        if (mapState.status != wgpu::MapAsyncStatus::Success) {
            Prime::log("GPU", "Dawn", "readTexture: map failed: %s", mapState.message);
            return false;
        }

        // A READ-ONLY mapping must use GetConstMappedRange. GetMappedRange
        // returns null on a MapMode::Read mapping by design, and Dawn logs
        // "Mapping is read-only" rather than failing loudly.
        const uint8_t* src_pixels =
            static_cast<const uint8_t*>(readback.GetConstMappedRange(0, paddedBytes));
        if (src_pixels == nullptr) {
            Prime::log("GPU", "Dawn", "readTexture: mapped range was null");
            return false;
        }

        // De-pad row by row into the caller's tightly packed buffer.
        uint8_t* dstBytes = static_cast<uint8_t*>(out);
        for (uint32_t y = 0; y < t->texHeight; ++y) {
            std::memcpy(dstBytes + y * tightRow,
                        src_pixels + y * alignedRow,
                        tightRow);
        }

        readback.Unmap();
        return true;
    }

} // namespace Prime::GPU::Dawn
