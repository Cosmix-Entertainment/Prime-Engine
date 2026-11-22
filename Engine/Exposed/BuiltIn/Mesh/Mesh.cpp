#include "Mesh.hpp"

// The SPIR-V below comes from PBS: it compiles triangle.slang and embeds the
// result as byte arrays. If this include fails, the shader step did not run -
// check Generated/Shaders/triangle.h exists.
#include "../../../../Generated/Shaders/triangle.h"

#include "../../../Platform/SDL/platform.h"

#include "../../../Core/Resources/Loaders/ObjLoader.hpp"

#include <cmath>
#include <cstdio>

// ---------------------------------------------------------------------------
// THE VERTEX FORMAT, AS THE PIPELINE SEES IT
// ---------------------------------------------------------------------------
//
// Prime::Vertex is position + normal + uv, 32 bytes:
//     offset 0   Vec3 position   12 bytes
//     offset 12  Vec3 normal     12 bytes
//     offset 24  Vec2 uv          8 bytes
//
// These offsets MUST match the shader's attribute declarations in
// triangle.slang. That coupling is the thing that breaks silently when a
// struct changes and a shader does not: the pipeline still builds, and the
// geometry draws with garbage normals or scrambled positions.
static const SDL_GPUVertexAttribute kVertexAttributes[] = {
    // location 0 -> POSITION
    { 0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, 0 },
    // location 1 -> NORMAL
    { 1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, 12 },
    // location 2 -> TEXCOORD0
    { 2, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, 24 },
};

Mesh::Mesh() {
    SetName("Mesh");

    // No components here: spawning a child from a constructor is unsafe, because
    // the object is not fully built and has no parent yet. OnReady() does it.

    // Build the pipeline only. With no geometry loaded this mesh draws nothing,
    // but the pipeline is ready for the first load() call.
    shader.create(app.gpu,
                  triangle_vs_spv, triangle_vs_spv_size,
                  triangle_fs_spv, triangle_fs_spv_size,
                  (Uint32)sizeof(Prime::Vertex),
                  kVertexAttributes,
                  (Uint32)(sizeof(kVertexAttributes) / sizeof(kVertexAttributes[0])),
                  gColorFormat, gDepthFormat,
                  "triangle");

    TriggerCall("Mesh Created");
}

Mesh::Mesh(const Prime::FileSystem::Path& modelPath) : Mesh() {
    // Delegating constructor: the default constructor above builds the
    // pipeline, and this one then loads geometry through it. That keeps the
    // pipeline setup in ONE place rather than duplicated.
    load(modelPath);
}

Mesh::~Mesh() {
    // NOTE: no GPU buffer is released here any more. The buffer belongs to the
    // MeshResource, which releases it when the last mesh using it goes. This
    // mesh only drops its reference.
    TriggerCall("Mesh Deleted");
}

bool Mesh::load(const Prime::FileSystem::Path& modelPath) {
    if (app.gpu == nullptr) {
        Prime::log("Mesh", nullptr, "Cannot Load: No GPU Device");
        return false;
    }

    // Ask the cache. First request for this path parses and uploads; every
    // later request returns the SAME resource - no second parse, no second
    // upload, no second buffer in VRAM.
    std::shared_ptr<Prime::MeshResource> loaded = Prime::resourceCache().getMesh(app.gpu, modelPath);
    if (loaded == nullptr) {
        Prime::log("Mesh", getHandle().describe().c_str(),
            "Load Failed For '%s'", modelPath.str().c_str());
        return false;
    }

    resource = std::move(loaded);
    Prime::log("Mesh", getHandle().describe().c_str(),
        "Using Resource '%s' (%zu tris)", resource->path().str().c_str(),
        resource->meshData().triangleCount());
    return true;
}

void Mesh::update() {
    // Advance the TRANSFORM COMPONENT's rotation by spinSpeed * deltaTime.
    //
    // Multiplying by deltaTime is what makes this frame-rate independent: at
    // 144 Hz deltaTime is smaller, so each step is smaller, and the object takes
    // the same number of SECONDS to complete a turn as at 60 Hz. Adding
    // spinSpeed directly per frame would run ~2.4x faster on a 144 Hz monitor.
    //
    // The rotation lives on the child Transform3D, not on the mesh. If there is
    // no transform (detached or never attached), there is nothing to spin.
    Transform3D* t = transform();
    if (t == nullptr) return;

    t->rotation.x += spinSpeed.x * PRuntimeInfo::deltaTime;
    t->rotation.y += spinSpeed.y * PRuntimeInfo::deltaTime;
    t->rotation.z += spinSpeed.z * PRuntimeInfo::deltaTime;
}

// Builds this mesh's model matrix: translate * rotate * scale.
// Rotation is applied as X then Y then Z, which is the usual convention.
static Mat4 modelMatrix(const Vec3& position, const Vec3& rotation, const Vec3& scale) {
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

    return Mat4::translation(position) * (rz * (ry * rx)) * Mat4::scale(scale);
}

void Mesh::draw(FrameContext* ctx) {
    // Four separate reasons this mesh might draw nothing, each checked rather
    // than assumed. Silently skipping is better than dereferencing a null.
    if (!shader.valid()) return;
    if (resource == nullptr || !resource->ready()) return;

    // No context at all, or no camera in it, means there is nothing to project
    // against. Skipping here is the honest outcome.
    if (ctx == nullptr || ctx->viewProjection == nullptr) return;

    // The mesh cannot draw without a command buffer and an open render pass.
    // Both come from the window, which opened them in beginFrame().
    if (ctx->commandBuffer == nullptr || ctx->renderPass == nullptr) return;

    // The matrix the shader needs is projection * view * model. The camera
    // already combined projection and view, so just multiply the model on the
    // right (models are applied first to a column vector).
    // The model matrix comes from the transform COMPONENT. With no transform
    // there is nothing to position this mesh with, so identity is the honest
    // choice - it draws at the origin, unrotated and unscaled.
    Mat4 model;
    if (Transform3D* t = transform()) {
        model = modelMatrix(t->position, t->rotation, t->scaleFactor);
    }

    Mat4 mvp = (*ctx->viewProjection) * model;

    // Push as raw floats. Mat4 is column-major, exactly 16 floats, and the
    // Slang ConstantBuffer expects the same bytes - no conversion needed.
    shader.pushMatrix(ctx->commandBuffer, mvp.m);

    // Record the draw INTO the pass the window opened. There is no "make
    // current" step: the command buffer already knows its context.
    SDL_BindGPUGraphicsPipeline(ctx->renderPass, shader.handle());

    // TWO buffers now: vertices and indices.
    SDL_GPUBufferBinding vertexBinding = {};
    vertexBinding.buffer = resource->buffer();
    vertexBinding.offset = 0;
    SDL_BindGPUVertexBuffers(ctx->renderPass, 0, &vertexBinding, 1);

    SDL_GPUBufferBinding indexBinding = {};
    indexBinding.buffer = resource->indexBuffer();
    indexBinding.offset = 0;
    SDL_BindGPUIndexBuffer(ctx->renderPass, &indexBinding, SDL_GPU_INDEXELEMENTSIZE_32BIT);

    // Indexed draw: the GPU reads each index and fetches that vertex. This is
    // what lets a cube store 24 vertices instead of 36.
    SDL_DrawGPUIndexedPrimitives(ctx->renderPass,
                                 resource->indexCount(),   // how many indices
                                 1,                        // one instance
                                 0,                        // first index
                                 0,                        // vertex offset
                                 0);                       // first instance
}

bool Mesh::ready() const {
    return shader.valid() && resource != nullptr && resource->ready();
}

void Mesh::setPosition(const Vec3& p) {
    if (Transform3D* t = transform()) t->position = p;
}

void Mesh::setRotation(const Vec3& radians) {
    if (Transform3D* t = transform()) t->rotation = radians;
}

void Mesh::setScale(const Vec3& scale) {
    if (Transform3D* t = transform()) t->scaleFactor = scale;
}

void Mesh::setSpin(const Vec3& radiansPerSecond) {
    spinSpeed = radiansPerSecond;
}

Vec3 Mesh::getRotation() const {
    if (Transform3D* t = transform()) return t->rotation;
    return Vec3(0.0f, 0.0f, 0.0f);
}

Vec3 Mesh::getPosition() const {
    if (Transform3D* t = transform()) return t->position;
    return Vec3(0.0f, 0.0f, 0.0f);
}

// Resolve the transform component. The handle may be invalid or its slot may
// have been released (transform detached/deleted), in which case resolve()
// returns nullptr - which is why a Handle is used instead of a raw pointer.
Transform3D* Mesh::transform() const {
    return static_cast<Transform3D*>(handleTable().resolve(transformHandle));
}

void Mesh::OnReady() {
    // Build this mesh's components.
    //
    // A Transform3D is a CHILD node, not a base class - the mesh HAS a transform
    // rather than BEING one. That is what makes it possible later to give a
    // mesh a transform that a parent's transform composes with.
    //
    // RequestCreate does the whole job: it spawns the class, records its type
    // name (so binding can find its fields), and attaches it - here, under this
    // mesh. One call, no separate attach step to forget.
    transformHandle = RequestCreate("Transform3D", "Mesh component", getHandle());

    if (!transformHandle.valid()) {
        Prime::log("Mesh", getHandle().describe().c_str(), "Failed to create Transform3D component");
    }
}
