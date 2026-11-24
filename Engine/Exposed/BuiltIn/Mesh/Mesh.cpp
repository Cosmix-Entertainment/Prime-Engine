#include "Mesh.hpp"

// The SPIR-V below comes from PBS: it compiles triangle.slang and embeds the
// result as byte arrays. If this include fails, the shader step did not run -
// check Generated/Shaders/triangle.h exists.
#include "../../../../Generated/Shaders/triangle.h"
#include "../../../../Generated/Shaders/depth_prepass.h"

#include "../../../Platform/SDL/platform.h"

#include "../../../Core/Resources/Loaders/ObjLoader.hpp"

// Frustum is dereferenced in draw() for the culling test, so the definition
// is needed here even though VisualInstance3D.hpp only forward-declares it.
#include "../../../Core/Math/Frustum.hpp"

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
// The attribute table moved into the GPU seam's SDL backend, because it is
// backend detail: SDL wants an array of SDL_GPUVertexAttribute, WebGPU wants a
// completely different structure. The engine now states only "3 attributes, 32
// bytes per vertex", and each backend derives what it needs from that.

Mesh::Mesh() {
    SetName("Mesh");

    // No components here: spawning a child from a constructor is unsafe, because
    // the object is not fully built and has no parent yet. OnReady() does it.

    // TWO pipelines, because the two passes want different fixed-function
    // state and SDL bakes that state into the pipeline at creation time.
    //
    //   1. colour pipeline  - writes colour, TESTS depth, and writes depth only
    //                         when no prepass will have filled it first
    //   2. depth pipeline   - no colour target at all, writes depth, and its
    //                         fragment shader does nothing
    //
    // THE COLOUR PIPELINE ALWAYS WRITES DEPTH.
    //
    // The tempting optimisation is depth-write OFF after a prepass, since the
    // depth values are already correct. I built that first and it was WRONG:
    // the same mesh is also drawn into the debug readback pass, which has no
    // prepass, so a depth-write-off pipeline there fills nothing and the
    // readback reports zero pixels. Verified as a real, reproducible bug.
    //
    // Keeping depth write ON costs a little bandwidth after a prepass and
    // removes an entire class of "which pass am I in?" state from the pipeline.
    // Correctness first; if the bandwidth ever matters, the fix is a THIRD
    // pipeline used only by prepass frames, not a flag on this one.
    // THE DEVICE COMES FROM THE SEAM NOW.
    //
    // Prime::GPU::createDevice() returns the one GPU connection; a Mesh does not
    // touch app.gpu any more. This is what lets the same code run on Dawn - the
    // mesh never learns which backend answered.
    shader.create(Prime::GPU::createDevice(),
                  triangle_vs_spv, triangle_vs_spv_size,
                  triangle_fs_spv, triangle_fs_spv_size,
                  (uint32_t)sizeof(Prime::Vertex),
                  3,                   // POSITION, NORMAL, TEXCOORD0
                  Prime::GPU::TextureFormat::BGRA8Unorm,   // seam reads the real one
                  Prime::GPU::TextureFormat::D32Float,
                  true,                // depthWrite: always on
                  "triangle");

    // The depth pipeline needs NO colour target, so it is created through a
    // different path - see createDepthOnly below.
    createDepthOnlyPipeline();

    TriggerCall("Mesh Created");
}

Mesh::Mesh(const Prime::FileSystem::Path& modelPath) : Mesh() {
    // Delegating constructor: the default constructor above builds the
    // pipeline, and this one then loads geometry through it. That keeps the
    // pipeline setup in ONE place rather than duplicated.
    load(modelPath);
}

Mesh::~Mesh() {
    // NOTE: no GEOMETRY buffer is released here any more. That belongs to the
    // MeshResource, which releases it when the last mesh using it goes. This
    // mesh only drops its reference.
    //
    TriggerCall("Mesh Deleted");
}

void Mesh::createDepthOnlyPipeline() {
    depthShader.createDepthOnly(Prime::GPU::createDevice(),
                                depth_prepass_vs_spv, depth_prepass_vs_spv_size,
                                depth_prepass_fs_spv, depth_prepass_fs_spv_size,
                                (uint32_t)sizeof(Prime::Vertex),
                                3,
                                Prime::GPU::TextureFormat::D32Float,
                                "depth_prepass");
}

void Mesh::setLights(const std::vector<const Light3D*>& l) {
    // A plain copy: the vector holds pointers into the tree, and the window
    // rebuilds it every frame, so there is nothing to own or free here.
    lights = l;
}

void Mesh::setDepthAlreadyWritten(bool written) {
    depthAlreadyWritten = written;
}

bool Mesh::load(const Prime::FileSystem::Path& modelPath) {
    if (Prime::GPU::createDevice() == nullptr) {
        Prime::log("Mesh", nullptr, "Cannot Load: No GPU Device");
        return false;
    }

    // Ask the cache. First request for this path parses and uploads; every
    // later request returns the SAME resource - no second parse, no second
    // upload, no second buffer in VRAM.
    std::shared_ptr<Prime::MeshResource> loaded =
        Prime::resourceCache().getMesh(Prime::GPU::createDevice(), modelPath);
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

void Mesh::draw(FrameContext* ctx) {
    // WHICH PIPELINE DO I BIND?
    //
    // A mesh owns TWO pipelines: a depth-only one (no colour target) and a
    // colour one (writes depth as it shades). Which to bind depends on whether
    // this frame has already filled depth:
    //
    //   prepass pass  -> depthAlreadyWritten == false -> depth pipeline
    //   colour pass   -> depthAlreadyWritten == true  -> colour pipeline
    //
    // WHERE THAT FLAG COMES FROM: the window pushes it down before each walk
    // (setDepthAlreadyWrittenIn). It travels in the node, not the FrameContext,
    // because it is a fact about the FRAME's structure, and only the window
    // knows that structure.
    //
    // TODAY THE DAWN PATH ALWAYS SETS IT TRUE: there is one colour+depth pass,
    // so the depth pipeline is built but never bound. It is kept because a
    // prepass is a planned optimisation - adding it back means setting the flag
    // false for the first walk and calling end_depth_prepass-equivalent logic,
    // not rewriting this function.
    bool inPrepass = !depthAlreadyWritten;

    // Four separate reasons this mesh might draw nothing, each checked rather
    // than assumed. Silently skipping is better than dereferencing a null.
    if (inPrepass) {
        if (!depthShader.valid()) return;
    } else {
        if (!shader.valid()) return;
    }
    if (resource == nullptr || !resource->ready()) return;

    // No context at all, or no camera in it, means there is nothing to project
    // against. Skipping here is the honest outcome.
    if (ctx == nullptr || ctx->viewProjection == nullptr) return;

    // The mesh needs a PASS to record into - not a particular backend's handles.
    //
    // THIS CHECK USED TO DEMAND ctx->commandBuffer AND ctx->renderPass, which are
    // SDL_GPU-only. Under Dawn the platform owns the encoder and both are null by
    // design, so the check rejected EVERY draw and the probe read back 0 pixels
    // with no error at all. The seam's pass is the backend-neutral answer and it
    // is what draw() uses below anyway.
    if (ctx->gpuPass == nullptr) return;

    // ---- THE WORLD MATRIX, WITH COMPOSITION ----
    //
    // localMatrix() is this mesh's own transform. Multiplying it by the
    // ancestor matrix that travelled down in the FrameContext puts it in WORLD
    // space - so a mesh parented under another mesh follows it.
    //
    // WHY THIS IS HERE AND NOT IN Transform3D::update(): see the comment on
    // FrameContext::parentWorld. In short, a Transform cannot see its owner's
    // ancestor chain, and tick() runs before the ancestors have computed their
    // matrices this frame - so doing it there would lag by a frame.
    //
    // With no ancestor (parentWorld == nullptr) this is exactly what it was
    // before composition existed: the mesh's own local matrix, unchanged.
    Mat4 model = worldMatrix(ctx->parentWorld);

    // ---- FRUSTUM CULLING ----
    //
    // Skip this mesh entirely if its bounding sphere is outside the visible
    // volume. Done BEFORE the mvp multiply and the uniform pushes, so a culled
    // mesh costs one distance test per plane and nothing else - no uniform
    // push, no draw call.
    //
    // WHERE THE SPHERE COMES FROM: MeshResource computed it ONCE at upload from
    // the vertices, in model space.
    //
    // THE CENTRE GOES THROUGH THE FULL COMPOSED MATRIX, not the transform's raw
    // position. With composition in place those are different: a child mesh's
    // local position says nothing about where it actually sits. Using the local
    // position would cull a child as if it were still at its parent's origin,
    // so children of a moving parent would pop in and out.
    //
    // THE RADIUS IS SCALED BY THE LARGEST AXIS: a sphere stays a sphere under
    // rotation, but scale stretches it into an ellipsoid. The largest of the
    // three scale factors keeps the sphere big enough to enclose that ellipsoid;
    // a smaller choice would make a stretched mesh vanish while still on screen.
    //
    // WHY NO CAMERA MEANS NO CULLING: ctx->frustum is null when no camera is in
    // play. "No camera" must not mean "nothing is visible", so the test is
    // skipped rather than failing closed.
    if (ctx->frustum != nullptr && resource->boundsRadius() > 0.0f) {
        const Vec3& local = resource->boundsCentre();
        float radius = resource->boundsRadius();

        // Model-space centre -> world space, through the composed matrix.
        Vec3 centre(
            model.m[0]*local.x + model.m[4]*local.y + model.m[8]*local.z  + model.m[12],
            model.m[1]*local.x + model.m[5]*local.y + model.m[9]*local.z  + model.m[13],
            model.m[2]*local.x + model.m[6]*local.y + model.m[10]*local.z + model.m[14]);

        // The scale along each axis is the length of that basis column.
        auto colLen = [&](int col) {
            float x = model.m[col*4+0], y = model.m[col*4+1], z = model.m[col*4+2];
            return std::sqrt(x*x + y*y + z*z);
        };
        float maxScale = std::fmax(std::fmax(colLen(0), colLen(1)), colLen(2));
        if (maxScale < 1e-6f) maxScale = 1.0f;   // degenerate: do not vanish
        radius *= maxScale;

        if (!ctx->frustum->intersectsSphere(centre, radius)) {
            return;   // entirely off-screen: no uniforms, no draw
        }
    }

    Mat4 mvp = (*ctx->viewProjection) * model;

    // THE PASS IS THE DRAWING CONTEXT NOW.
    //
    // Every operation below - pipeline, uniforms, buffers, the draw - goes
    // through this object. It is the seam's render pass, which wraps whatever the
    // backend opened.
    Prime::GPU::Pass* pass = ctx->gpuPass;
    if (pass == nullptr) return;

    // Push as raw floats. Mat4 is column-major, exactly 16 floats, and the
    // Slang ConstantBuffer expects the same bytes - no conversion needed.
    // BOTH matrices: mvp places the vertex on screen, model puts it in the
    // world so lighting measures a real distance to the light.
    //
    // ONE PUSH OF 32 FLOATS, not two. Slot 0 on the vertex stage is a single
    // uniform buffer holding {mvp, model}; pushing it as two separate calls
    // would fill slot 0 twice and the second would overwrite the first.
    float matrices[32];
    for (int i = 0; i < 16; ++i) { matrices[i] = mvp.m[i]; matrices[16 + i] = model.m[i]; }
    pass->pushUniform(Prime::GPU::ShaderStage::Vertex, 0, matrices, sizeof(matrices));

    // Record the draw INTO the pass the window opened. There is no "make
    // current" step: the pass already knows its targets.
    //
    // The pipeline differs per pass. A depth-only pipeline has no colour target,
    // so binding it into the COLOUR pass would fail; binding the colour pipeline
    // into the depth pass would fail for the same reason in reverse. Both write
    // the same depth values from the same mvp, which is why the geometry lines
    // up exactly between the passes.
    pass->setPipeline(inPrepass ? depthShader.handle() : shader.handle());

    // Push the lights AFTER the pipeline bind and BEFORE the draw.
    //
    // The depth pass does not need them - its fragment shader writes nothing, so
    // lighting would be wasted work. Pushing them there would also be harmless,
    // but skipping keeps the prepass as cheap as it is meant to be.
    if (!inPrepass) {
        LightBlock block = {};

        // AMBIENT IS ONE VALUE PER FRAME, not per light.
        //
        // With one light it could live in the light; with many, summing an
        // ambient term per light would multiply the floor by the light count and
        // wash the scene out. So the block carries one ambient, taken from the
        // first light that has an opinion.
        //
        // The default keeps an unlit surface dark grey rather than pure black -
        // black is indistinguishable from a broken pipeline.
        float ambient = 0.15f;

        // ---- PACK EVERY LIGHT INTO ONE FLAT SEGMENT ARRAY ----
        //
        // This is where "many lights" and "weird shapes" turn out to be the SAME
        // feature. A light does not hand over a shape - it hands over SEGMENTS:
        //
        //     point light    1 segment, both endpoints equal
        //     line light     1 segment
        //     bezier curve   N chained segments (tessellated inside the light)
        //
        // The shader never learns what a curve is. It loops over segments.
        int used = 0;
        int dropped = 0;

        for (const Light3D* l : lights) {
            if (l == nullptr) continue;

            // A DISABLED LIGHT IS NOT A DROPPED LIGHT.
            //
            // buildSegments() returns 0 for a disabled light, on purpose: it
            // must not occupy slots in a 32-segment array shared by every light
            // in the scene. But the "dropped" check below compares the number
            // written against the number expected, so a disabled light looked
            // identical to one that had been cut short by a full array.
            //
            // The symptom was a log line that contradicted itself:
            //     "1 light(s) dropped: segment array full (1/32 used)"
            // 1 of 32 used is obviously not full. Skipping disabled lights here
            // keeps "dropped" meaning exactly one thing: a light that had
            // segments to write and ran out of room.
            if (!l->isEnabled()) continue;

            // Ambient comes from the first light, so a scene with one light
            // behaves exactly as it did before multi-light support.
            if (used == 0) ambient = l->getAmbient();

            // The light's composed world transform - the SAME matrix the mesh
            // uses, because the light lives in the same subtree. A light
            // parented under a moving node must light the scene from where the
            // node put it, and its whole shape must move with it.
            Mat4 lightWorld = l->worldMatrix(ctx->parentWorld);

            const int remaining = kMaxLightSegments - used;
            if (remaining <= 0) { ++dropped; continue; }

            const int written = l->buildSegments(lightWorld, &block.segments[used], remaining);
            used += written;

            // A light whose shape needed more room than was left has been cut
            // short. Count it so the frame can say so rather than silently
            // rendering a partial curve.
            if (written < (l->isCurved() ? l->getSubdivisions() : 1)) ++dropped;
        }

        // meta.x is the REAL segment count; the shader loops to this number and
        // ignores the rest of the fixed array. meta.y is the ambient floor.
        block.meta[0] = (float)used;
        block.meta[1] = ambient;
        block.meta[2] = 0.0f;
        block.meta[3] = 0.0f;

        // DROPPING IS LOGGED, NOT SILENT.
        //
        // Past 32 segments the array is full and extra lights are skipped. That
        // is visible (the scene is darker than it should be) but easy to mistake
        // for a lighting bug, so it is named once per frame instead of left to
        // be discovered.
        if (dropped > 0) {
            Prime::log("Mesh", "Lights",
                "%d light(s) dropped: segment array full (%d/%d used)",
                dropped, used, kMaxLightSegments);
        }

        // FRAGMENT stage, slot 0. The fragment shader is the one that reads
        // LightParams for shading - the vertex shader reads the matrices.
        pass->pushUniform(Prime::GPU::ShaderStage::Fragment, 0, &block, sizeof(block));
    }

    // TWO buffers now: vertices and indices, bound through the PASS obtained
    // above. Everything a draw needs - pipeline, buffers, uniforms, the draw
    // itself - goes through it, so a Mesh never learns which backend is
    // recording.
    pass->setVertexBuffer(resource->buffer());
    pass->setIndexBuffer(resource->indexBuffer());

    // Indexed draw: the GPU reads each index and fetches that vertex. This is
    // what lets a cube store 24 vertices instead of 36.
    pass->drawIndexed(resource->indexCount(), resource->vertexCount());
}

bool Mesh::hasGeometry() const {
    return shader.valid() && resource != nullptr && resource->ready();
}

void Mesh::setSpin(const Vec3& radiansPerSecond) {
    spinSpeed = radiansPerSecond;
}

// Resolve the transform component. The handle may be invalid or its slot may
// have been released (transform detached/deleted), in which case resolve()
// returns nullptr - which is why a Handle is used instead of a raw pointer.
void Mesh::OnReady() {
    // THE BASE CLASS OWNS THE TRANSFORM NOW.
    //
    // VisualInstance3D::OnReady() creates this node's Transform3D component. It
    // used to be created here, which meant a Light3D (which does not derive from
    // Mesh) had no transform at all and could not be moved by anything.
    //
    // Calling the base FIRST is required: everything below that reads the
    // transform would otherwise see nothing. A subclass that overrides OnReady()
    // and forgets this call gets a node with no transform, and setPosition()
    // silently does nothing - which was a real bug once already.
    VisualInstance3D::OnReady();

    // Nothing else to build yet. A mesh's geometry is loaded explicitly with
    // load(), because construction cannot touch the GPU.
}
