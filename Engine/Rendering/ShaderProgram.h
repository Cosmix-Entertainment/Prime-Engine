#pragma once

#include "Rendering/GPU/GPU.hpp"

#include <cstddef>
#include <cstdint>

// ===========================================================================
// Engine/Rendering/ShaderProgram.h - the pipeline wrapper, over the GPU seam
// ===========================================================================
//
// WHAT CHANGED
// ------------
// This class used to talk to SDL_GPU directly: it held `SDL_GPUDevice*`,
// `SDL_GPUShader*` twice and `SDL_GPUGraphicsPipeline*`, and every draw in the
// engine reached through it. That made it the biggest obstacle to a second
// backend - a header naming SDL_GPUGraphicsPipeline cannot compile against
// Dawn.
//
// Now it holds seam objects and nothing else. It is a thin convenience over
// Prime::GPU: the same job, with the backend hidden.
//
// WHY IT SURVIVES AT ALL rather than being deleted in favour of the seam:
// callers want a small object that owns "a vertex shader, a fragment shader and
// the pipeline they make". The seam's createPipeline() takes a descriptor with
// several fields; this class bundles the things every caller in this engine says
// the same way (SPIR-V bytes in, pipeline out). Deleting it would make every call
// site longer for no gain.
//
// WHY A PIPELINE IS MORE THAN A PROGRAM
// -------------------------------------
// GL let you change blend/depth/raster state at draw time. SDL_GPU and WebGPU
// both bake that state into the pipeline object, so it must be known up front.
// That is why creation takes a vertex layout and target formats: those are part
// of the pipeline, not separate calls.
//
// THE DESCRIPTOR-SET TRAP (this cost hours)
// -----------------------------------------
// SDL3 GPU requires uniform buffers in a specific descriptor set:
//     vertex shaders   -> DescriptorSet 1
//     fragment shaders -> DescriptorSet 3
// Slang's plain `uniform float4x4 mvp` emits DescriptorSet 0, so
// SDL_PushGPUVertexUniformData silently does nothing: the matrix reads as zero,
// mul(mvp, pos) collapses to (0,0,0,0), and NOTHING draws with no error at all.
// The shader must declare it explicitly:
//
//     struct GlobalParams { float4x4 mvp; };
//     [[vk::binding(0, 1)]]                 // binding 0, descriptor set 1
//     ConstantBuffer<GlobalParams> globalParams;
//
// Note [[vk::binding]] on a plain `uniform` is IGNORED (warning only) - it has
// to be ConstantBuffer<T>.
//
// NOT an Exposed: a pipeline is a GPU resource, not a tree node. No handle, no
// name, no parent, no children.
class ShaderProgram {
    private:
        // The seam objects. Opaque to everyone outside this class.
        Prime::GPU::Device*       device = nullptr;
        Prime::GPU::ShaderModule* vs = nullptr;
        Prime::GPU::ShaderModule* fs = nullptr;
        Prime::GPU::Pipeline*     pipeline = nullptr;

        // How many floats per vertex, and how many attributes. Kept so a caller
        // can ask; the pipeline already has this baked in.
        uint32_t vertexStride = 0;
        uint32_t attributeCount = 0;

        // Which kind of pipeline these stages are for. The depth pipeline's
        // fragment shader declares no uniforms, so it needs a different count.
        enum class Stage { Color, Depth };

        // Build the two shader stages, then the pipeline from them.
        //
        // vsUniforms / fsUniforms are how many uniform buffers EACH STAGE
        // declares. They are parameters because the stages genuinely differ: a
        // normal pipeline reads one in each, while the light gizmo's fragment
        // shader reads none at all. A count that does not match the SPIR-V makes
        // the data silently never arrive - the pipeline still builds and the draw
        // still issues, but nothing appears.
        bool build(Stage stage,
                   const unsigned char* vsCode, size_t vsSize,
                   const unsigned char* fsCode, size_t fsSize,
                   uint32_t vsUniforms, uint32_t fsUniforms,
                   Prime::GPU::PrimitiveType primitive,
                   bool hasColorTarget,
                   bool depthWrite,
                   const char* debugName);

    public:
        ShaderProgram();
        ~ShaderProgram();

        // No copy: two ShaderPrograms holding the same pipeline handle would
        // both try to destroy it.
        ShaderProgram(const ShaderProgram&) = delete;
        ShaderProgram& operator=(const ShaderProgram&) = delete;

        // Build the COLOUR pipeline: shades a surface.
        //
        // `depthWrite` controls whether it writes depth. With a depth prepass the
        // depth is already filled, so the colour pipeline must TEST against it
        // but NOT write it. Depth TEST always stays on: that is what discards
        // hidden fragments before their shader runs.
        //
        // `attributeCount` 0 means "no vertex buffer" - every vertex generated in
        // the shader from the vertex index. Only the gizmo does that.
        bool create(Prime::GPU::Device* dev,
                    const unsigned char* vsCode, size_t vsSize,
                    const unsigned char* fsCode, size_t fsSize,
                    uint32_t stride,
                    uint32_t attributeCount,
                    Prime::GPU::TextureFormat colorFormat,
                    Prime::GPU::TextureFormat depthFormat,
                    bool depthWrite,
                    const char* debugName);

        // Build a DEPTH-ONLY pipeline: zero colour targets, depth write ON.
        //
        // Why a separate function rather than a flag: the colour target COUNT
        // differs, not just a value. create() takes a colour format because it
        // always has one target; a depth-only pipeline has none, so there is no
        // format to pass. Two different shapes of call.
        bool createDepthOnly(Prime::GPU::Device* dev,
                             const unsigned char* vsCode, size_t vsSize,
                             const unsigned char* fsCode, size_t fsSize,
                             uint32_t stride,
                             uint32_t attributeCount,
                             Prime::GPU::TextureFormat depthFormat,
                             const char* debugName);

        // Build a pipeline for a LIGHT GIZMO: no vertex buffer, line primitives.
        //
        // WHY A SEPARATE ENTRY POINT rather than another flag on create(): three
        // things differ at once, and each is fixed-function state baked into the
        // pipeline - zero vertex buffers, LINELIST primitive, and depth write OFF
        // (a gizmo is decoration and must not occlude real geometry). A flag per
        // difference would be three booleans that all have to be set correctly
        // together; a named function says what it is for.
        bool createLightGizmo(Prime::GPU::Device* dev,
                              const unsigned char* vsCode, size_t vsSize,
                              const unsigned char* fsCode, size_t fsSize,
                              Prime::GPU::TextureFormat colorFormat,
                              Prime::GPU::TextureFormat depthFormat,
                              const char* debugName);

        bool valid() const { return pipeline != nullptr && pipeline->valid(); }

        // The seam pipeline, for a Pass to bind.
        Prime::GPU::Pipeline* handle() const { return pipeline; }

        // Record a gizmo draw into a pass. No buffers are bound because the
        // vertex shader generates every vertex from SV_VertexID - the only input
        // is how many vertices to draw.
        void drawGizmo(Prime::GPU::Pass* pass, uint32_t vertexCount);

        // The device this pipeline belongs to.
        Prime::GPU::Device* gpuDevice() const { return device; }

        uint32_t stride() const { return vertexStride; }
        uint32_t attributes() const { return attributeCount; }
};
