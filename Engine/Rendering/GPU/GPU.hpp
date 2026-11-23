#pragma once

// ===========================================================================
// Engine/Rendering/GPU/GPU.hpp — the graphics seam
// ===========================================================================
//
// WHAT THIS IS
// ------------
// One interface the engine talks to instead of talking to SDL_GPU directly.
// Two things follow from that:
//
//   1. The engine's headers stop naming SDL types. Today `SDL_GPUDevice` appears
//      nine times and `SDL_GPUBuffer` six times across engine headers. Every one
//      of those is a place Dawn could not compile against. After this, the
//      engine names only Prime::GPU::*.
//
//   2. A second backend becomes ADDITIVE rather than a rewrite. SDL_GPU stays
//      the first implementation; Dawn becomes a second one, developed beside it
//      while the engine keeps rendering and keeps being verifiable.
//
// WHY THIS IS WORTH THE BOTHER
// ----------------------------
// A migration that swaps the renderer in one commit cannot be debugged: when
// nothing appears, you do not know whether it is the pipeline, the binding, the
// uniform, or the draw. A seam means the engine renders through the SAME
// interface with either backend, so a difference between them is the only thing
// that can be wrong. That is what makes the move tractable.
//
// WHY VIRTUAL FUNCTIONS AND NOT FUNCTION POINTERS
// -----------------------------------------------
// These are COARSE-GRAINED calls: one per draw, one per buffer creation, one per
// pass. A virtual call costs a few nanoseconds; a draw costs microseconds and a
// buffer creation costs milliseconds. The overhead is unmeasurable here, and a
// virtual interface is far easier to read than a table of function pointers.
//
// WHY OPAQUE HANDLES AND NOT TEMPLATES
// ------------------------------------
// A template seam would put the backend type in every signature, so every
// engine header would still depend on the backend. `struct Buffer;` declared
// here names nothing, so a header including GPU.hpp needs no backend at all.
// The backend defines the real struct; the seam only passes pointers around.
//
// THE EIGHT CONCEPTS
// ------------------
//   Device        the GPU connection; creates everything else
//   Buffer        vertex/index/storage data living in VRAM
//   Texture       a render target or a sampled image
//   ShaderModule  compiled shader code (SPIR-V)
//   Pipeline      fixed-function state + shaders, baked at creation
//   Pass          one render pass: what to draw into, and the draws themselves
//   UniformSlot   per-draw data handed to a shader  <- the hard one, see below
//   Swapchain     the window's presentable images
//
// THE HARD ONE: UniformSlot
// -------------------------
// SDL_GPU lets you PUSH uniform data per draw:
//
//     SDL_PushGPUVertexUniformData(cmd, slot, data, size);
//
// WebGPU (and therefore Dawn) has NO push constants. The same effect needs a
// uniform buffer holding every draw's data for the frame, plus a DYNAMIC OFFSET
// per draw selecting a slice.
//
// So the seam exposes the push-shaped call the engine already uses, and each
// backend implements it however it must:
//
//   SDL   -> forwards straight to SDL_PushGPU*UniformData. Nothing to do.
//   Dawn  -> appends the bytes to a frame-wide ring buffer, records the offset,
//            and at draw time binds that offset. The alignment rule (offsets
//            must be a multiple of minUniformBufferOffsetAlignment, typically
//            256) is handled INSIDE the backend, so no engine call site needs to
//            know about it.
//
// Keeping the seam's shape close to what the engine does today means migrating
// call sites is mechanical: `SDL_PushGPUVertexUniformData(...)` becomes
// `pass->pushUniform(...)`. The interesting work stays in the backend, where it
// belongs.

#include <cstddef>
#include <cstdint>

namespace Prime::GPU {

    // -----------------------------------------------------------------------
    // Opaque backend handles
    // -----------------------------------------------------------------------
    //
    // Declared but never defined here. The backend defines them. A pointer to
    // an incomplete type is enough to pass around, and it keeps every backend
    // type out of every engine header - which is the entire point of a seam.
    struct DeviceImpl;
    struct BufferImpl;
    struct TextureImpl;
    struct ShaderModuleImpl;
    struct PipelineImpl;
    struct PassImpl;
    struct SwapchainImpl;

    // -----------------------------------------------------------------------
    // Enumerations the engine needs to name
    // -----------------------------------------------------------------------
    //
    // These are deliberately SMALL. Every value here is one the engine actually
    // uses. A seam that mirrors an entire backend API is not a seam, it is a
    // copy of the backend - and it would have to grow every time either backend
    // does.

    // The pixel format of a colour target.
    //
    // WHY BGRA AND RGBA BOTH EXIST: SDL's Vulkan swapchain is B8G8R8A8_UNORM,
    // while an offscreen target this engine creates for pixel readback is
    // RGBA8. Those are genuinely different byte orders, and confusing them is a
    // real bug that already cost time: a readback looking for RGBA in a BGRA
    // buffer reports zero pixels and looks like nothing drew.
    enum class TextureFormat {
        BGRA8Unorm,   // swapchain colour
        RGBA8Unorm,   // offscreen colour, used for readback
        D32Float,     // depth
    };

    // How a draw's vertices are interpreted.
    enum class PrimitiveType {
        TriangleList,
        LineList,     // used by the light gizmo
    };

    // Which shader stage a uniform goes to.
    //
    // WHY THIS EXISTS AS A PARAMETER: the light gizmo's VERTEX shader reads the
    // light's endpoints, while a mesh's FRAGMENT shader does. Pushing to the
    // wrong stage is silent - the data simply never arrives - and it already
    // caused an invisible gizmo. Naming the stage at the call site makes the
    // mistake visible in the code.
    enum class ShaderStage {
        Vertex,
        Fragment,
    };

    // -----------------------------------------------------------------------
    // Device — the GPU connection
    // -----------------------------------------------------------------------
    // Forward declarations, for the places where one concept mentions another
    // before it is fully defined. A pointer is all that is needed.
    class Pass;

    class Device {
        public:
            virtual ~Device() = default;

            // True when the device exists and is usable. A device that failed to
            // come up is not a crash; it is "draws nothing", which is honest.
            virtual bool valid() const = 0;

            // The format the window's swapchain uses. A pipeline must match it,
            // so this is the value every colour pipeline is built from. Exposed
            // on the device rather than as a global because it is a property of
            // the display, not of the engine.
            virtual TextureFormat swapchainFormat() const = 0;

            // The format depth targets use. Same reasoning.
            virtual TextureFormat depthFormat() const = 0;
    };

    // -----------------------------------------------------------------------
    // Buffer — data living in VRAM
    // -----------------------------------------------------------------------
    class Buffer {
        public:
            virtual ~Buffer() = default;
            virtual uint32_t size() const = 0;
    };

    // What a buffer is for. Backends need this to pick the right memory type.
    enum class BufferUsage {
        Vertex,
        Index,
    };

    // -----------------------------------------------------------------------
    // Texture — a render target or sampled image
    // -----------------------------------------------------------------------
    class Texture {
        public:
            virtual ~Texture() = default;

            virtual uint32_t width() const = 0;
            virtual uint32_t height() const = 0;

            // True when this texture can be rendered into.
            virtual bool isRenderTarget() const = 0;

            // True when this texture can be copied to the CPU for readback.
            // Prime-Engine proves everything by reading pixels back, so this is
            // not a debug-only capability - it is the evidence method.
            virtual bool isReadable() const = 0;
    };

    // -----------------------------------------------------------------------
    // ShaderModule — compiled shader code
    // -----------------------------------------------------------------------
    class ShaderModule {
        public:
            virtual ~ShaderModule() = default;
            virtual bool valid() const = 0;
    };

    // -----------------------------------------------------------------------
    // Pipeline — fixed-function state baked at creation
    // -----------------------------------------------------------------------
    //
    // A pipeline is immutable. Blend, depth, raster state and shaders are all
    // part of it, because both SDL_GPU and WebGPU bake those in - there is no
    // "change it at draw time". Two behaviours means two pipelines.
    class Pipeline {
        public:
            virtual ~Pipeline() = default;
            virtual bool valid() const = 0;

            // Bind this pipeline into a pass.
            virtual void bind(Pass* pass) = 0;
    };

    // What a pipeline is built from.
    //
    // Deliberately a plain struct of plain values: it describes the pipeline,
    // it does not contain backend objects. That is what lets a caller build a
    // PipelineDesc without knowing which backend will consume it.
    struct PipelineDesc {
        const ShaderModule* vertexShader = nullptr;
        const ShaderModule* fragmentShader = nullptr;

        // How many bytes one vertex occupies. 0 means "no vertex buffer", which
        // is legal and is what the light gizmo uses - it generates every vertex
        // from the vertex index.
        uint32_t vertexStride = 0;

        // How many attributes the vertex shader reads. Must match vertexStride:
        // 0/0 for a generated-geometry pipeline, 3/32 for a position+normal+uv
        // mesh.
        uint32_t vertexAttributeCount = 0;

        PrimitiveType primitive = PrimitiveType::TriangleList;

        TextureFormat colorFormat = TextureFormat::BGRA8Unorm;

        // False for a pipeline with no colour target at all - the depth prepass.
        bool hasColorTarget = true;

        bool hasDepthTarget = true;
        TextureFormat depthFormat = TextureFormat::D32Float;

        // Whether this pipeline writes depth. The prepass pipeline writes; a
        // colour pipeline drawn AFTER a prepass does not (the values are already
        // correct). Depth TEST stays on either way.
        bool depthWrite = true;

        // How many uniform buffers each stage declares.
        //
        // WHY THIS IS EXPLICIT AND NOT GUESSED: a mismatch between this number
        // and the shader's own declaration is SILENT. The pipeline builds, the
        // draw issues, and nothing appears - because the data never arrived.
        // That exact bug made the light gizmo invisible for hours.
        uint32_t vertexUniforms = 1;
        uint32_t fragmentUniforms = 1;

        const char* debugName = "";
    };

    // -----------------------------------------------------------------------
    // Pass — one render pass
    // -----------------------------------------------------------------------
    //
    // A pass is the scope in which draws happen. Begin it with a colour target
    // and optionally a depth target, record draws, end it. This is a "scope",
    // not immediate mode: the backend batches the whole thing.
    class Pass {
        public:
            virtual ~Pass() = default;

            // Bind a pipeline, then the buffers it reads, then draw.
            virtual void setPipeline(Pipeline* pipeline) = 0;

            // Bind a vertex buffer at a slot. Slot 0 for a single-buffer mesh.
            virtual void setVertexBuffer(Buffer* buffer) = 0;

            // Bind an index buffer.
            virtual void setIndexBuffer(Buffer* buffer) = 0;

            // Per-draw uniform data.
            //
            // `slot` is the binding slot WITHIN THE STAGE, 0..3. That is the
            // number that matters: [[vk::binding(N, ...)]]'s FIRST argument, not
            // the descriptor set. Getting this wrong is silent and already cost
            // hours - two uniforms both mapping to slot 0 means the second never
            // arrives.
            virtual void pushUniform(ShaderStage stage, uint32_t slot,
                                     const void* data, uint32_t size) = 0;

            // Draw `indexCount` indices. `vertexCount` is how many vertices the
            // index buffer refers to - some backends need it, some do not.
            virtual void drawIndexed(uint32_t indexCount, uint32_t vertexCount) = 0;

            // Draw `vertexCount` vertices with NO vertex buffer. Used by the
            // light gizmo, which generates its geometry from the vertex index.
            virtual void draw(uint32_t vertexCount) = 0;

            // End the pass. Must be called exactly once per begin.
            virtual void end() = 0;
    };

    // -----------------------------------------------------------------------
    // Swapchain — the window's presentable images
    // -----------------------------------------------------------------------
    //
    // A swapchain is the bridge between the GPU and a window. Each frame you
    // ask it for the texture to draw into, draw, then present it.
    class Swapchain {
        public:
            virtual ~Swapchain() = default;

            // The texture to render THIS frame into. Valid only until the next
            // present.
            //
            // WHY THIS CAN RETURN NULL: a window can be minimised, in which case
            // there is nothing to draw into. That is not an error - it means
            // "skip this frame".
            virtual Texture* currentTexture() = 0;

            // Hand the drawn frame to the window system.
            //
            // MUST be called after the pass that drew into currentTexture() has
            // ENDED. Presenting mid-pass hands the compositor a half-drawn
            // frame.
            virtual void present() = 0;

            // Resize the swapchain's images. Called when the window changes
            // size; the old images are released and new ones created at the new
            // dimensions.
            virtual void resize(uint32_t width, uint32_t height) = 0;
    };

    // Which native window system the handles in createSwapchain() come from.
    //
    // WHY THE ENGINE HAS TO SAY: Dawn needs to know how to interpret the
    // handles. An X11 window is an integer id plus a Display*; a Wayland surface
    // is a wl_surface* plus a wl_display*. They are not interchangeable, and
    // guessing wrong fails silently with "Unsupported sType".
    enum class NativeWindowKind {
        Xlib,      // X11 / XWayland: display = Display*, surface = (void*)windowId
        Wayland,   // Wayland: display = wl_display*, surface = wl_surface*
    };

    // -----------------------------------------------------------------------
    // Device creation
    // -----------------------------------------------------------------------
    //
    // A free function rather than a Device method: you cannot call a method to
    // create the object you do not have yet. The backend supplies the
    // implementation; the engine only sees Device*.
    //
    // Returns nullptr on failure, having logged why. A null device is a normal
    // answer - the engine then draws nothing rather than crashing.
    Device* createDevice();

    // Release a device and everything created from it. Buffers, textures,
    // pipelines and shader modules must be released BEFORE this - GPU handles
    // are not garbage collected, and releasing one after its device is gone is
    // a use-after-free.
    void destroyDevice(Device* device);

    // -----------------------------------------------------------------------
    // Resource creation
    // -----------------------------------------------------------------------
    //
    // Each of these takes the Device so the backend knows which GPU to use. The
    // engine never calls a backend directly.

    Buffer* createBuffer(Device* device, BufferUsage usage,
                         const void* data, uint32_t size);

    void destroyBuffer(Device* device, Buffer* buffer);

    Texture* createTexture(Device* device, uint32_t width, uint32_t height,
                           TextureFormat format, bool renderTarget, bool readable);

    void destroyTexture(Device* device, Texture* texture);

    ShaderModule* createShaderModule(Device* device,
                                     const unsigned char* spirv, size_t size,
                                     ShaderStage stage, const char* debugName);

    void destroyShaderModule(Device* device, ShaderModule* module);

    Pipeline* createPipeline(Device* device, const PipelineDesc& desc);

    void destroyPipeline(Device* device, Pipeline* pipeline);

    // -----------------------------------------------------------------------
    // Wrapping an ALREADY-OPEN render pass
    // -----------------------------------------------------------------------
    //
    // WHY THIS EXISTS: the platform layer opens the render pass (it owns the
    // command buffer, the swapchain texture and the depth texture). The seam
    // must not take that over - windowing is not a GPU concern. So the backend
    // is handed the pass the platform already opened and wraps it, giving the
    // engine a backend-neutral object to record draws into.
    //
    // `backendPass` and `backendCommandBuffer` are the raw handles as the
    // backend's own types. Passing them as void* keeps this header free of any
    // backend type - the SDL backend casts them back to SDL_GPURenderPass*.
    //
    // Returns nullptr if the handles are null, so a caller cannot accidentally
    // record into nothing.
    Pass* wrapPass(Device* device, void* backendPass, void* backendCommandBuffer);

    // Free the wrapper. Does NOT end the render pass - the platform opened it
    // and the platform closes it. Ending it here would be a double end.
    void releasePass(Pass* pass);

    // -----------------------------------------------------------------------
    // BEGINNING A PASS THE SEAM OWNS
    // -----------------------------------------------------------------------
    //
    // wrapPass() is for a pass the PLATFORM opened (the window's frame). This is
    // for a pass the SEAM opens, which is what an offscreen render needs - and
    // offscreen is how every pixel proof in this engine is made.
    //
    // `colorTarget` and `depthTarget` may be null: a depth-only pass passes null
    // colour, and a colour pass with no depth passes null depth. That mirrors
    // the SDL reality where a pass can have zero colour targets.
    //
    // Returns nullptr if the device cannot begin a pass. Call end() on it (or
    // releasePass) when finished.
    Pass* beginPass(Device* device, Texture* colorTarget, Texture* depthTarget);

    // -----------------------------------------------------------------------
    // SWAPCHAIN CREATION
    // -----------------------------------------------------------------------
    //
    // `nativeDisplay` and `nativeSurface` are raw handles the PLATFORM layer
    // extracted from the window. The backend never touches the window itself:
    // windowing is not a GPU concern, and keeping it out is what lets this header
    // name no platform type.
    //
    // Returns nullptr on failure, having logged why.
    Swapchain* createSwapchain(Device* device, NativeWindowKind kind,
                               void* nativeDisplay, void* nativeSurface);

    void destroySwapchain(Swapchain* swapchain);

    // -----------------------------------------------------------------------
    // READING A TEXTURE BACK TO THE CPU
    // -----------------------------------------------------------------------
    //
    // Prime-Engine proves everything by reading pixels back rather than trusting
    // an exit code, so this is a first-class seam operation, not a debug extra.
    //
    // `out` receives tightly packed RGBA8 bytes, width*height*4. The texture
    // must have been created with readable=true.
    //
    // Returns false when the texture is not readable or the GPU refuses.
    bool readTexture(Device* device, Texture* texture, void* out, uint32_t outSize);

} // namespace Prime::GPU
