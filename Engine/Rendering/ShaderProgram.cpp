#include "ShaderProgram.h"

#include <cstdio>

// Prime::log() lives in Core/Log/Engine.hpp.
#include "../Core/Log/Engine.hpp"

ShaderProgram::ShaderProgram() {
    // Empty by design. create() needs a live GPU device, and a Mesh may be
    // constructed before the window exists - so construction must be free of
    // any GPU call.
}

ShaderProgram::~ShaderProgram() {
    // GPU objects are not garbage-collected; every handle must be released.
    if (pipeline != nullptr && device != nullptr) {
        SDL_ReleaseGPUGraphicsPipeline(device, pipeline);
    }
    if (vs != nullptr && device != nullptr) {
        SDL_ReleaseGPUShader(device, vs);
    }
    if (fs != nullptr && device != nullptr) {
        SDL_ReleaseGPUShader(device, fs);
    }
}

bool ShaderProgram::buildStages(const unsigned char* vsCode, size_t vsSize,
                                const unsigned char* fsCode, size_t fsSize,
                                const char* debugName) {
    // STEP 1: vertex shader.
    //
    // num_uniform_buffers = 1 because the shader reads one ConstantBuffer.
    // SDL validates this against the SPIR-V at pipeline creation, so getting
    // it wrong fails loudly here rather than silently at draw time.
    SDL_GPUShaderCreateInfo vsInfo = {};
    vsInfo.code = vsCode;
    vsInfo.code_size = vsSize;
    vsInfo.entrypoint = "main";
    vsInfo.format = SDL_GPU_SHADERFORMAT_SPIRV;
    vsInfo.stage = SDL_GPU_SHADERSTAGE_VERTEX;
    vsInfo.num_uniform_buffers = 1;

    vs = SDL_CreateGPUShader(device, &vsInfo);
    if (vs == nullptr) {
        Prime::log("Shader", debugName, "VERTEX STAGE FAILED: %s", SDL_GetError());
        return false;
    }

    // STEP 2: fragment shader. If this fails the vertex shader is released by
    // the destructor, but returning here is clearer than leaving it dangling.
    SDL_GPUShaderCreateInfo fsInfo = {};
    fsInfo.code = fsCode;
    fsInfo.code_size = fsSize;
    fsInfo.entrypoint = "main";
    fsInfo.format = SDL_GPU_SHADERFORMAT_SPIRV;
    fsInfo.stage = SDL_GPU_SHADERSTAGE_FRAGMENT;
    fsInfo.num_uniform_buffers = 0;   // this fragment shader reads no uniforms

    fs = SDL_CreateGPUShader(device, &fsInfo);
    if (fs == nullptr) {
        Prime::log("Shader", debugName, "FRAGMENT STAGE FAILED: %s", SDL_GetError());
        return false;
    }

    return true;
}

bool ShaderProgram::create(SDL_GPUDevice* dev,
                           const unsigned char* vsCode, size_t vsSize,
                           const unsigned char* fsCode, size_t fsSize,
                           Uint32 stride,
                           const SDL_GPUVertexAttribute* attributes, Uint32 attrs,
                           SDL_GPUTextureFormat colorFormat,
                           SDL_GPUTextureFormat depthFormat,
                           const char* debugName) {
    device = dev;
    vertexStride = stride;
    attributeCount = attrs;

    if (!buildStages(vsCode, vsSize, fsCode, fsSize, debugName)) {
        return false;
    }

    // STEP 3: the pipeline. Fixed-function state lives here, not at draw time.
    SDL_GPUVertexBufferDescription bufferDesc = {};
    bufferDesc.slot = 0;
    // The stride is sizeof(Prime::Vertex) - how many bytes one vertex occupies.
    bufferDesc.pitch = vertexStride;
    bufferDesc.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;

    // The attribute list comes from the caller, because the vertex format is a
    // property of the DATA, not of this class. A position-only mesh, a
    // position+normal+uv mesh and a skinned mesh all want different attribute
    // sets - so hardcoding one float3 here was only ever right for the triangle.
    //
    // Each attribute's `location` must match the shader's input order:
    // location 0 -> POSITION, 1 -> NORMAL, 2 -> TEXCOORD0.

    SDL_GPUGraphicsPipelineCreateInfo info = {};
    info.vertex_shader = vs;
    info.fragment_shader = fs;

    info.vertex_input_state.vertex_buffer_descriptions = &bufferDesc;
    info.vertex_input_state.num_vertex_buffers = 1;
    info.vertex_input_state.vertex_attributes = attributes;
    info.vertex_input_state.num_vertex_attributes = attributeCount;

    info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;

    // Fill triangles, cull nothing (the triangle spins, so either winding can
    // face the camera), counter-clockwise front face.
    info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    info.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;

    info.multisample_state.sample_count = SDL_GPU_SAMPLECOUNT_1;

    // Depth test ON and depth write ON. Without this, overlapping meshes
    // resolve by draw order instead of distance.
    info.depth_stencil_state.enable_depth_test = true;
    info.depth_stencil_state.enable_depth_write = true;
    info.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS;

    // ONE colour target. A render pass with more targets than the pipeline
    // declares draws nothing, silently - learned the hard way.
    info.target_info.num_color_targets = 1;
    SDL_GPUColorTargetDescription colorTarget = {};
    colorTarget.format = colorFormat;
    info.target_info.color_target_descriptions = &colorTarget;
    info.target_info.has_depth_stencil_target = true;
    info.target_info.depth_stencil_format = depthFormat;

    pipeline = SDL_CreateGPUGraphicsPipeline(device, &info);
    if (pipeline == nullptr) {
        Prime::log("Shader", debugName, "PIPELINE FAILED: %s", SDL_GetError());
        return false;
    }

    // The pipeline holds its own reference to the shaders, so ours can go.
    // Keeping them wastes two GPU objects for no benefit.
    SDL_ReleaseGPUShader(device, vs);
    SDL_ReleaseGPUShader(device, fs);
    vs = nullptr;
    fs = nullptr;

    Prime::log("Shader", debugName, "Built Successfully");
    return true;
}

bool ShaderProgram::valid() const {
    return pipeline != nullptr;
}

SDL_GPUGraphicsPipeline* ShaderProgram::handle() const {
    return pipeline;
}

void ShaderProgram::pushMatrix(SDL_GPUCommandBuffer* cmd, const float* matrix) const {
    if (cmd == nullptr || matrix == nullptr) return;

    // 16 floats = one mat4. Slot 0 is the first vertex uniform slot; the
    // shader's ConstantBuffer must be declared at DescriptorSet 1 for SDL to
    // route this data to it (see the header comment).
    SDL_PushGPUVertexUniformData(cmd, 0, matrix, 16 * sizeof(float));
}
