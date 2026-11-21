#include "Mesh.hpp"

// The SPIR-V below comes from PBS: it compiles triangle.slang and embeds the
// result as byte arrays. If this include fails, the shader step did not run -
// check Generated/Shaders/triangle.h exists.
#include "../../../../Generated/Shaders/triangle.h"

#include "../../../Platform/SDL/platform.h"

#include <cstdio>
#include <cstring>
#include <cmath>

Mesh::Mesh() {
    SetName("Mesh");

    // A triangle that is genuinely 3D, not flat. The three points are spread
    // across all three axes so that spinning around Y shows real depth rather
    // than the triangle collapsing to a line and vanishing edge-on.
    float vertices[] = {
         0.0f,  0.5f, 0.0f,   // apex, slightly up
         0.5f, -0.5f, 0.5f,   // front-right foot
        -0.5f, -0.5f, -0.5f,  // back-left foot
    };

    // STEP 1: create the GPU buffer. On SDL_GPU a buffer cannot be written
    // directly - data goes through a transfer buffer and a copy pass, which is
    // the equivalent of glBufferData but explicit.
    SDL_GPUBufferCreateInfo bufferInfo = {};
    bufferInfo.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
    bufferInfo.size = sizeof(vertices);
    vertexBuffer = SDL_CreateGPUBuffer(app.gpu, &bufferInfo);
    if (vertexBuffer == nullptr) {
        printf("[%s] [Mesh] [Vertex Buffer Failed: %s]\n", GetTime().c_str(), SDL_GetError());
        return;
    }

    // STEP 2: stage the data in a CPU-visible transfer buffer.
    SDL_GPUTransferBufferCreateInfo transferInfo = {};
    transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    transferInfo.size = sizeof(vertices);
    SDL_GPUTransferBuffer* transfer = SDL_CreateGPUTransferBuffer(app.gpu, &transferInfo);
    if (transfer == nullptr) {
        printf("[%s] [Mesh] [Transfer Buffer Failed: %s]\n", GetTime().c_str(), SDL_GetError());
        return;
    }

    void* mapped = SDL_MapGPUTransferBuffer(app.gpu, transfer, false);
    memcpy(mapped, vertices, sizeof(vertices));
    SDL_UnmapGPUTransferBuffer(app.gpu, transfer);

    // STEP 3: record the upload into its own command buffer and submit it.
    // This is a one-off, so it does not belong in the per-frame command buffer.
    SDL_GPUCommandBuffer* uploadCmd = SDL_AcquireGPUCommandBuffer(app.gpu);
    SDL_GPUCopyPass* copyPass = SDL_BeginGPUCopyPass(uploadCmd);
    SDL_GPUTransferBufferLocation source = {};
    source.transfer_buffer = transfer;
    source.offset = 0;
    SDL_GPUBufferRegion destination = {};
    destination.buffer = vertexBuffer;
    destination.offset = 0;
    destination.size = (Uint32)sizeof(vertices);
    SDL_UploadToGPUBuffer(copyPass, &source, &destination, true);
    SDL_EndGPUCopyPass(copyPass);
    SDL_SubmitGPUCommandBuffer(uploadCmd);
    SDL_ReleaseGPUTransferBuffer(app.gpu, transfer);

    // STEP 4: build the pipeline. 3 floats per vertex, 1 attribute, targeting
    // the window's swapchain format and the shared depth format.
    if (!shader.create(app.gpu,
                       triangle_vs_spv, triangle_vs_spv_size,
                       triangle_fs_spv, triangle_fs_spv_size,
                       3, 1,
                       gColorFormat, gDepthFormat,
                       "triangle")) {
        TriggerCall("Mesh Created (shader FAILED)");
        return;
    }

    TriggerCall("Mesh Created");
}

Mesh::~Mesh() {
    if (vertexBuffer != nullptr) {
        SDL_ReleaseGPUBuffer(app.gpu, vertexBuffer);
        vertexBuffer = nullptr;
    }
    TriggerCall("Mesh Deleted");
}

void Mesh::update() {
    // Advance rotation by spinSpeed * deltaTime.
    //
    // Multiplying by deltaTime is what makes this frame-rate independent: at
    // 144 Hz deltaTime is smaller, so each step is smaller, and the object
    // takes the same number of SECONDS to complete a turn as at 60 Hz. Adding
    // spinSpeed directly per frame would run ~2.4x faster on a 144 Hz monitor.
    rotation.x += spinSpeed.x * ProtoInfo::deltaTime;
    rotation.y += spinSpeed.y * ProtoInfo::deltaTime;
    rotation.z += spinSpeed.z * ProtoInfo::deltaTime;
}

// Builds this mesh's model matrix: translate * rotate * scale.
// Rotation is applied as X then Y then Z, which is the usual convention.
static Mat4 modelMatrix(const Vec3& offset, const Vec3& rotation, const Vec3& scale) {
    Mat4 rx, ry, rz;
    float cx = std::cos(rotation.x), sx = std::sin(rotation.x);
    float cy = std::cos(rotation.y), sy = std::sin(rotation.y);
    float cz = std::cos(rotation.z), sz = std::sin(rotation.z);

    rx.at(1,1) = cx; rx.at(1,2) = -sx;
    rx.at(2,1) = sx; rx.at(2,2) =  cx;

    ry.at(0,0) =  cy; ry.at(0,2) = sy;
    ry.at(2,0) = -sy; ry.at(2,2) = cy;

    rz.at(0,0) = cz; rz.at(0,1) = -sz;
    rz.at(1,0) = sz; rz.at(1,1) =  cz;

    return Mat4::translation(offset) * (rz * (ry * rx)) * Mat4::scale(scale);
}

void Mesh::draw(FrameContext* ctx) {
    if (!shader.valid() || vertexBuffer == nullptr) return;

    // No context at all, or no camera in it, means there is nothing to project
    // against. Skipping here is the honest outcome.
    if (ctx == nullptr || ctx->viewProjection == nullptr) return;

    // The mesh cannot draw without a command buffer and an open render pass.
    // Both come from the window, which opened them in beginFrame().
    if (ctx->commandBuffer == nullptr || ctx->renderPass == nullptr) return;

    // The matrix the shader needs is projection * view * model. The camera
    // already combined projection and view, so just multiply the model on the
    // right (models are applied first to a column vector).
    Mat4 mvp = (*ctx->viewProjection) * modelMatrix(offset, rotation, scaleFactor);

    // Push as raw floats. Mat4 is column-major, exactly 16 floats, and the
    // Slang ConstantBuffer expects the same bytes - no conversion needed.
    shader.pushMatrix(ctx->commandBuffer, mvp.m);

    // Record the draw INTO the pass the window opened. There is no "make
    // current" step: the command buffer already knows its context.
    SDL_BindGPUGraphicsPipeline(ctx->renderPass, shader.handle());

    SDL_GPUBufferBinding binding = {};
    binding.buffer = vertexBuffer;
    binding.offset = 0;
    SDL_BindGPUVertexBuffers(ctx->renderPass, 0, &binding, 1);

    SDL_DrawGPUPrimitives(ctx->renderPass, 3, 1, 0, 0);
}

bool Mesh::ready() const {
    return shader.valid() && vertexBuffer != nullptr;
}

void Mesh::setOffset(const Vec3& o) {
    offset = o;
}

void Mesh::setRotation(const Vec3& radians) {
    rotation = radians;
}

void Mesh::setScale(const Vec3& s) {
    scaleFactor = s;
}

void Mesh::setSpin(const Vec3& radiansPerSecond) {
    spinSpeed = radiansPerSecond;
}

Vec3 Mesh::getRotation() const {
    return rotation;
}

Vec3 Mesh::getOffset() const {
    return offset;
}
