#include "ShaderProgram.h"

#include "../Core/Log/Engine.hpp"

// ===========================================================================
// ShaderProgram.cpp - pipeline creation and gizmo drawing, over the GPU seam
// ===========================================================================
//
// Every SDL_GPU call that used to live here is now a Prime::GPU call. The
// interesting consequences:
//
//   * The staging dance for buffers is gone from this file entirely - it lives
//     inside the SDL backend, where it belongs.
//   * Uniform pushes are gone too: they are a PASS operation now (a draw's data
//     goes to the pass being recorded), not a pipeline operation. That is the
//     correct shape for WebGPU, where per-draw data is a bind group with a
//     dynamic offset rather than a global push.

ShaderProgram::ShaderProgram() {
    // Empty by design. Creation needs a live GPU device, and a Mesh may be
    // constructed before the window exists - so construction must be free of any
    // GPU call.
}

ShaderProgram::~ShaderProgram() {
    // GPU objects are not garbage-collected; every handle must be released.
    // Order does not matter here (shaders and pipeline are independent), but the
    // device must still be alive - which is why a ShaderProgram must not outlive
    // its device.
    if (device != nullptr) {
        if (pipeline != nullptr) {
            Prime::GPU::destroyPipeline(device, pipeline);
            pipeline = nullptr;
        }
        if (vs != nullptr) {
            Prime::GPU::destroyShaderModule(device, vs);
            vs = nullptr;
        }
        if (fs != nullptr) {
            Prime::GPU::destroyShaderModule(device, fs);
            fs = nullptr;
        }
    }
}

bool ShaderProgram::build(Stage stage,
                          const unsigned char* vsCode, size_t vsSize,
                          const unsigned char* fsCode, size_t fsSize,
                          uint32_t vsUniforms, uint32_t fsUniforms,
                          Prime::GPU::PrimitiveType primitive,
                          bool hasColorTarget,
                          bool depthWrite,
                          const char* debugName) {
    if (device == nullptr) return false;

    // ---- The two shader stages ----
    //
    // A pipeline needs BOTH. SDL asserts 'Fragment shader cannot be NULL!' when
    // building one, so even a depth-only pipeline gets a fragment shader - it
    // simply writes nothing.
    vs = Prime::GPU::createShaderModule(device, vsCode, vsSize,
                                        Prime::GPU::ShaderStage::Vertex, debugName);
    if (vs == nullptr) {
        Prime::log("Shader", debugName, "Vertex Stage Failed");
        return false;
    }

    fs = Prime::GPU::createShaderModule(device, fsCode, fsSize,
                                        Prime::GPU::ShaderStage::Fragment, debugName);
    if (fs == nullptr) {
        Prime::log("Shader", debugName, "Fragment Stage Failed");
        return false;
    }

    // ---- The pipeline ----
    //
    // Every field here is fixed-function state baked into the pipeline. Both
    // SDL_GPU and WebGPU work this way: there is no "change it at draw time".
    Prime::GPU::PipelineDesc desc = {};
    desc.vertexShader   = vs;
    desc.fragmentShader = fs;

    // Vertex layout. The seam derives the attribute list from the COUNT, so the
    // only things a caller states are the stride and the count.
    desc.vertexStride         = vertexStride;
    desc.vertexAttributeCount = attributeCount;

    desc.primitive = primitive;

    desc.hasColorTarget = hasColorTarget;
    desc.colorFormat    = device->swapchainFormat();

    desc.hasDepthTarget = true;
    desc.depthFormat    = device->depthFormat();

    desc.depthWrite = depthWrite;

    // The per-stage uniform counts. A mismatch against the SPIR-V is SILENT -
    // the pipeline builds, the draw issues, nothing appears. That exact bug made
    // the light gizmo invisible for hours.
    desc.vertexUniforms   = vsUniforms;
    desc.fragmentUniforms = fsUniforms;

    desc.debugName = debugName;

    pipeline = Prime::GPU::createPipeline(device, desc);
    if (pipeline == nullptr) {
        Prime::log("Shader", debugName, "Pipeline Failed");
        return false;
    }

    Prime::log("Shader", debugName,
               stage == Stage::Depth ? "Depth-Only Pipeline Built Successfully"
                                     : "Built Successfully");
    return true;
}

bool ShaderProgram::create(Prime::GPU::Device* dev,
                           const unsigned char* vsCode, size_t vsSize,
                           const unsigned char* fsCode, size_t fsSize,
                           uint32_t stride,
                           uint32_t attributeCount,
                           Prime::GPU::TextureFormat colorFormat,
                           Prime::GPU::TextureFormat depthFormat,
                           bool depthWrite,
                           const char* debugName) {
    device = dev;
    vertexStride = stride;
    this->attributeCount = attributeCount;

    // BOTH stages read one ConstantBuffer: the vertex shader GlobalParams
    // (mvp+model) and the fragment shader LightParams.
    (void)colorFormat;   // the seam reads the format from the device
    (void)depthFormat;
    return build(Stage::Color, vsCode, vsSize, fsCode, fsSize,
                 1, 1, Prime::GPU::PrimitiveType::TriangleList,
                 true, depthWrite, debugName);
}

bool ShaderProgram::createDepthOnly(Prime::GPU::Device* dev,
                                    const unsigned char* vsCode, size_t vsSize,
                                    const unsigned char* fsCode, size_t fsSize,
                                    uint32_t stride,
                                    uint32_t attributeCount,
                                    Prime::GPU::TextureFormat depthFormat,
                                    const char* debugName) {
    device = dev;
    vertexStride = stride;
    this->attributeCount = attributeCount;

    (void)depthFormat;

    // NO colour target. The depth shader's fragment stage writes nothing and
    // reads no uniforms, so its fragment uniform count is 0.
    return build(Stage::Depth, vsCode, vsSize, fsCode, fsSize,
                 1, 0, Prime::GPU::PrimitiveType::TriangleList,
                 false, true, debugName);
}

bool ShaderProgram::createLightGizmo(Prime::GPU::Device* dev,
                                     const unsigned char* vsCode, size_t vsSize,
                                     const unsigned char* fsCode, size_t fsSize,
                                     Prime::GPU::TextureFormat colorFormat,
                                     Prime::GPU::TextureFormat depthFormat,
                                     const char* debugName) {
    device = dev;
    vertexStride = 0;      // no vertex buffer: geometry comes from the shader
    attributeCount = 0;

    (void)colorFormat;
    (void)depthFormat;

    // THE GIZMO'S STAGES DIFFER: the vertex shader reads GlobalParams and
    // LightParams, but the fragment shader reads NOTHING - it just returns the
    // colour the vertex shader computed. Telling SDL the fragment stage has one
    // uniform when it has none is what made the gizmo invisible.
    //
    // Depth write OFF: a gizmo is decoration and must not occlude real geometry.
    // Depth TEST stays on, so a light behind a wall is correctly hidden.
    return build(Stage::Color, vsCode, vsSize, fsCode, fsSize,
                 1, 0, Prime::GPU::PrimitiveType::LineList,
                 true, false, debugName);
}

void ShaderProgram::drawGizmo(Prime::GPU::Pass* pass, uint32_t vertexCount) {
    if (pass == nullptr || pipeline == nullptr) return;

    // No vertex buffer binding: there is nothing to bind. The shader makes the
    // geometry.
    pass->setPipeline(pipeline);
    pass->draw(vertexCount);
}
