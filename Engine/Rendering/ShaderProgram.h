#pragma once

#include <SDL3/SDL.h>
#include <cstddef>

// ===========================================================================
// Engine/Rendering/ShaderProgram.h - the GPU pipeline wrapper (SDL3 GPU)
// ===========================================================================
//
// Same job as the old shader.h: "given SPIR-V text, give me a working GPU
// pipeline back, and say so loudly if that failed". The difference is that a
// GL *program* (vertex+fragment linked, uniforms via a UBO) becomes an SDL
// *pipeline* (vertex+fragment + fixed-function state baked in).
//
// WHY A PIPELINE IS MORE THAN A PROGRAM
// -------------------------------------
// GL let you change blend/depth/raster state at draw time. SDL_GPU bakes that
// state into the pipeline object, so it must be known up front. That is why
// create() takes a vertex layout and a target format: those are part of the
// pipeline, not separate calls.
//
// THE DESCRIPTOR-SET TRAP (this cost hours in Tests/SDLProof/)
// -----------------------------------------------------------
// SDL3 GPU requires uniform buffers in a specific descriptor set:
//     vertex shaders   -> DescriptorSet 1
//     fragment shaders -> DescriptorSet 3
// Slang's plain `uniform float4x4 mvp` emits DescriptorSet 0, so
// SDL_PushGPUVertexUniformData silently does nothing: the matrix reads as
// zero, mul(mvp, pos) collapses to (0,0,0,0), and NOTHING draws with no error
// at all. The shader must declare it explicitly:
//
//     struct GlobalParams { float4x4 mvp; };
//     [[vk::binding(0, 1)]]                 // binding 0, descriptor set 1
//     ConstantBuffer<GlobalParams> globalParams;
//
// Note [[vk::binding]] on a plain `uniform` is IGNORED (warning only) - it has
// to be ConstantBuffer<T>.
//
// NOT an Exposed: a pipeline is a GPU resource, not a tree node. No UUID, no
// name, no parent, no children.
class ShaderProgram {
    private:
        SDL_GPUDevice* device = nullptr;
        SDL_GPUShader* vs = nullptr;
        SDL_GPUShader* fs = nullptr;
        SDL_GPUGraphicsPipeline* pipeline = nullptr;

        // How many floats per vertex, and how many attributes. Needed to build
        // the vertex input state.
        Uint32 vertexStride = 0;
        Uint32 attributeCount = 0;

        bool buildStages(const unsigned char* vsCode, size_t vsSize,
                         const unsigned char* fsCode, size_t fsSize,
                         const char* debugName);

    public:
        ShaderProgram();
        ~ShaderProgram();

        // No copy: two ShaderPrograms holding the same pipeline handle would
        // both try to destroy it.
        ShaderProgram(const ShaderProgram&) = delete;
        ShaderProgram& operator=(const ShaderProgram&) = delete;

        // Build the pipeline. `vsCode`/`fsCode` are SPIR-V blobs emitted by
        // slangc. Returns false and prints why on failure; a failed build
        // leaves the object invalid so drawing degrades to "draws nothing"
        // rather than crashing.
        bool create(SDL_GPUDevice* dev,
                    const unsigned char* vsCode, size_t vsSize,
                    const unsigned char* fsCode, size_t fsSize,
                    Uint32 vertexStride,
                    const SDL_GPUVertexAttribute* attributes,
                    Uint32 attributeCount,
                    SDL_GPUTextureFormat colorFormat,
                    SDL_GPUTextureFormat depthFormat,
                    const char* debugName);

        bool valid() const;
        SDL_GPUGraphicsPipeline* handle() const;

        // Push the view-projection-model matrix to uniform slot 0. Must be
        // called on the command buffer BEFORE the draw, and can be called
        // during a render pass.
        void pushMatrix(SDL_GPUCommandBuffer* cmd, const float* matrix) const;
};
