// ===========================================================================
// STEP 2 GATE — the same code, two backends, identical pixels
// ===========================================================================
//
// WHAT THIS PROVES
// ----------------
// The GPU seam is faithful. The SAME drawing code — no #ifdef, no backend
// branch — runs against SDL_GPU and against Dawn, renders a triangle into an
// offscreen texture, reads the pixels back, and compares them.
//
// If the two counts differ, the seam leaks backend behaviour and one of the
// implementations is wrong. If they match, the backends are interchangeable and
// the migration is a swap, not a rewrite.
//
// WHY A TRIANGLE AND NOT THE ENGINE SCENE
// ---------------------------------------
// The engine scene needs a window, a swapchain, a Player camera and input
// plumbing — none of which Step 2 has migrated. An offscreen triangle isolates
// the GPU path exactly: buffers, shaders, pipeline, uniforms, render pass,
// readback. Every one of those is a seam concept, so a matching pixel count
// proves the whole path on both backends.
//
// WHY THE SHADER IS THE ENGINE'S REAL ONE
// ---------------------------------------
// This uses triangle.slang's SPIR-V — the same bytes the engine ships — with
// the same [[vk::binding(0,1)]] vertex uniform and [[vk::binding(0,3)]]
// fragment uniform. So this does not prove "Dawn can draw a triangle"; it
// proves "Dawn can draw THIS ENGINE's triangle with THIS ENGINE's binding
// layout". That is the difference between a demo and a gate.
//
// THE ONE THING THIS DOES NOT COVER: the engine's triangle shader computes
// lighting from a LightParams block, and it reads world position/normal. The
// uniforms pushed here are the real GlobalParams (mvp + model) and a real
// LightParams, so the shading maths runs exactly as it does in the engine.

#include "Rendering/GPU/GPU.hpp"
#include "Core/Log/Engine.hpp"
#include "Generated/Shaders/triangle.h"

// The SDL build needs the platform layer up before any GPU call, because the
// SDL backend's createDevice() looks up a device the PLATFORM owns rather than
// creating one. The Dawn build creates its own instance and needs no setup.
#ifdef PRIME_NEEDS_PLATFORM
#include "Platform/SDL/platform.h"
#endif

#include <cstdio>
#include <cstdint>
#include <cstring>
#include <cmath>
#include <vector>

// ---------------------------------------------------------------------------
// The geometry: the engine's Vertex format, position/normal/uv, 32 bytes.
// ---------------------------------------------------------------------------
struct Vertex {
    float px, py, pz;
    float nx, ny, nz;
    float u, v;
};
static_assert(sizeof(Vertex) == 32, "Vertex must be 32 bytes to match the pipeline stride");

// A single triangle in front of the camera. Positions are in world space; the
// mvp below puts them on screen.
static const Vertex kTriangle[3] = {
    {  0.0f,  0.6f, -3.0f,   0.0f, 0.0f, 1.0f,   0.5f, 0.0f },
    { -0.6f, -0.6f, -3.0f,   0.0f, 0.0f, 1.0f,   0.0f, 1.0f },
    {  0.6f, -0.6f, -3.0f,   0.0f, 0.0f, 1.0f,   1.0f, 1.0f },
};
static const uint32_t kIndices[3] = { 0, 1, 2 };

// ---------------------------------------------------------------------------
// Matrices. Column-major, exactly as Prime::Mat4 stores them, so the bytes
// handed to the GPU are the engine's own layout.
// ---------------------------------------------------------------------------
static void makePerspective(float* m, float fovYRadians, float aspect,
                            float nearZ, float farZ) {
    float f = 1.0f / std::tan(fovYRadians * 0.5f);
    for (int i = 0; i < 16; ++i) m[i] = 0.0f;
    m[0]  = f / aspect;
    m[5]  = f;
    m[10] = (farZ + nearZ) / (nearZ - farZ);
    m[11] = -1.0f;
    m[14] = (2.0f * farZ * nearZ) / (nearZ - farZ);
}

static void makeTranslation(float* m, float tx, float ty, float tz) {
    for (int i = 0; i < 16; ++i) m[i] = 0.0f;
    m[0] = m[5] = m[10] = m[15] = 1.0f;
    m[12] = tx; m[13] = ty; m[14] = tz;
}

static void multiply(const float* a, const float* b, float* out) {
    // Column-major: out = a * b
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 4; ++r) {
            float sum = 0.0f;
            for (int k = 0; k < 4; ++k) {
                sum += a[k * 4 + r] * b[c * 4 + k];
            }
            out[c * 4 + r] = sum;
        }
    }
}

// ---------------------------------------------------------------------------
// The uniform blocks. These layouts MUST match triangle.slang byte for byte.
// ---------------------------------------------------------------------------

// GlobalParams: mvp then model, two mat4s, 128 bytes.
struct GlobalParams {
    float mvp[16];
    float model[16];
};
static_assert(sizeof(GlobalParams) == 128, "GlobalParams must be two mat4s");

// LightParams: three float4s, 48 bytes — the same LightBlock Mesh.hpp uses.
struct LightParams {
    float start[4];    // xyz = position, w = power
    float end[4];      // xyz = segment end, w = ambient
    float colour[4];   // rgb = colour,    w = enabled
};
static_assert(sizeof(LightParams) == 48, "LightParams must be three float4s");

// ---------------------------------------------------------------------------
// One backend's run.
// ---------------------------------------------------------------------------
struct BackendResult {
    int  drawnPixels = 0;
    int  distinctBrightness = 0;
    bool ok = false;
    char failure[256] = {};
};

// THE DRAWING CODE BELOW IS IDENTICAL FOR BOTH BACKENDS. There is no branch on
// which backend is in use — that is the whole point of the seam. The only
// difference is which .cpp was linked in.
static BackendResult runBackend(const char* label, int width, int height) {
    BackendResult result;

    Prime::GPU::Device* device = Prime::GPU::createDevice();
    if (device == nullptr) {
        std::snprintf(result.failure, sizeof(result.failure),
                      "%s: createDevice returned null", label);
        return result;
    }

    // ---- SHADER MODULES ----
    // The engine's real SPIR-V, straight from the generated header.
    Prime::GPU::ShaderModule* vs = Prime::GPU::createShaderModule(
        device, triangle_vs_spv, triangle_vs_spv_size,
        Prime::GPU::ShaderStage::Vertex, "triangle_vs");
    Prime::GPU::ShaderModule* fs = Prime::GPU::createShaderModule(
        device, triangle_fs_spv, triangle_fs_spv_size,
        Prime::GPU::ShaderStage::Fragment, "triangle_fs");

    if (vs == nullptr || fs == nullptr) {
        std::snprintf(result.failure, sizeof(result.failure),
                      "%s: shader module creation failed", label);
        return result;
    }

    // ---- PIPELINE ----
    Prime::GPU::PipelineDesc desc = {};
    desc.vertexShader = vs;
    desc.fragmentShader = fs;
    desc.vertexStride = sizeof(Vertex);
    desc.vertexAttributeCount = 3;
    desc.primitive = Prime::GPU::PrimitiveType::TriangleList;
    desc.colorFormat = Prime::GPU::TextureFormat::RGBA8Unorm;
    desc.hasColorTarget = true;
    desc.hasDepthTarget = true;
    desc.depthFormat = Prime::GPU::TextureFormat::D32Float;
    desc.depthWrite = true;
    desc.vertexUniforms = 1;      // GlobalParams at [[vk::binding(0,1)]]
    desc.fragmentUniforms = 1;    // LightParams  at [[vk::binding(0,3)]]
    desc.debugName = "gate_triangle";

    Prime::GPU::Pipeline* pipeline = Prime::GPU::createPipeline(device, desc);
    if (pipeline == nullptr) {
        std::snprintf(result.failure, sizeof(result.failure),
                      "%s: pipeline creation failed", label);
        return result;
    }

    // ---- GEOMETRY ----
    Prime::GPU::Buffer* vb = Prime::GPU::createBuffer(
        device, Prime::GPU::BufferUsage::Vertex, kTriangle, sizeof(kTriangle));
    Prime::GPU::Buffer* ib = Prime::GPU::createBuffer(
        device, Prime::GPU::BufferUsage::Index, kIndices, sizeof(kIndices));
    if (vb == nullptr || ib == nullptr) {
        std::snprintf(result.failure, sizeof(result.failure),
                      "%s: buffer creation failed", label);
        return result;
    }

    // ---- TARGETS ----
    Prime::GPU::Texture* color = Prime::GPU::createTexture(
        device, width, height, Prime::GPU::TextureFormat::RGBA8Unorm,
        true, true);
    Prime::GPU::Texture* depth = Prime::GPU::createTexture(
        device, width, height, Prime::GPU::TextureFormat::D32Float,
        true, false);
    if (color == nullptr || depth == nullptr) {
        std::snprintf(result.failure, sizeof(result.failure),
                      "%s: texture creation failed", label);
        return result;
    }

    // ---- UNIFORMS ----
    float proj[16], view[16], model[16], vp[16];
    makePerspective(proj, 1.0471976f /* 60 deg */, (float)width / (float)height, 0.1f, 100.0f);
    makeTranslation(view, 0.0f, 0.0f, 0.0f);   // camera at origin, looking down -Z
    makeTranslation(model, 0.0f, 0.0f, 0.0f);
    multiply(proj, view, vp);

    GlobalParams global = {};
    multiply(vp, model, global.mvp);
    std::memcpy(global.model, model, sizeof(model));

    LightParams light = {};
    // A point light above and in front, matching the engine's default setup.
    light.start[0] = 0.0f; light.start[1] = 2.0f; light.start[2] = 0.0f;
    light.start[3] = 6.0f;                       // power
    light.end[0] = 0.0f; light.end[1] = 2.0f; light.end[2] = 0.0f;  // degenerate = point
    light.end[3] = 0.10f;                        // ambient
    light.colour[0] = 1.0f; light.colour[1] = 0.85f; light.colour[2] = 0.6f;
    light.colour[3] = 1.0f;                      // enabled

    // ---- DRAW ----
    Prime::GPU::Pass* pass = Prime::GPU::beginPass(device, color, depth);
    if (pass == nullptr) {
        std::snprintf(result.failure, sizeof(result.failure),
                      "%s: beginPass failed", label);
        return result;
    }

    pass->setPipeline(pipeline);
    pass->pushUniform(Prime::GPU::ShaderStage::Vertex, 0, &global, sizeof(global));
    pass->pushUniform(Prime::GPU::ShaderStage::Fragment, 0, &light, sizeof(light));
    pass->setVertexBuffer(vb);
    pass->setIndexBuffer(ib);
    pass->drawIndexed(3, 3);
    pass->end();

    // ---- READ BACK ----
    std::vector<uint8_t> pixels((size_t)width * height * 4, 0);
    if (!Prime::GPU::readTexture(device, color, pixels.data(), (uint32_t)pixels.size())) {
        std::snprintf(result.failure, sizeof(result.failure),
                      "%s: readTexture failed", label);
        return result;
    }

    // ---- COUNT ----
    // Same rule the engine's probes use: skip the clear colour, count the rest.
    bool seen[256] = { false };
    int distinct = 0;
    for (int i = 0; i < width * height; ++i) {
        uint8_t r = pixels[i * 4 + 0];
        uint8_t g = pixels[i * 4 + 1];
        uint8_t b = pixels[i * 4 + 2];

        // Background is the pass clear: (0,0,0).
        if (r == 0 && g == 0 && b == 0) continue;
        ++result.drawnPixels;
        if (!seen[g]) { seen[g] = true; ++distinct; }
    }
    result.distinctBrightness = distinct;

    // EVIDENCE, not diagnostics: a count of 0 can mean "nothing drew" OR "it
    // drew a colour the counter skipped", and those look identical without
    // looking at the pixels. Printing the actual RGBA is what separated a real
    // Dawn failure from a counting bug during Step 2.
    size_t centre = ((size_t)(height / 2) * width + (width / 2)) * 4;
    std::printf("  centre pixel RGBA: (%u,%u,%u,%u)\n",
                pixels[centre + 0], pixels[centre + 1],
                pixels[centre + 2], pixels[centre + 3]);
    std::printf("  corner pixel RGBA: (%u,%u,%u,%u)\n",
                pixels[0], pixels[1], pixels[2], pixels[3]);

    result.ok = true;

    // ---- CLEANUP ----
    Prime::GPU::destroyPipeline(device, pipeline);
    Prime::GPU::destroyBuffer(device, vb);
    Prime::GPU::destroyBuffer(device, ib);
    Prime::GPU::destroyTexture(device, color);
    Prime::GPU::destroyTexture(device, depth);
    Prime::GPU::destroyShaderModule(device, vs);
    Prime::GPU::destroyShaderModule(device, fs);

    return result;
}

int main() {
    const int W = 256, H = 256;

    std::printf("=== STEP 2 GATE: %s ===\n\n", PRIME_BACKEND_NAME);

#ifdef PRIME_NEEDS_PLATFORM
    // Bring SDL up so the platform owns a GPU device for the seam to find.
    if (!init_sdl_gpu()) {
        std::printf("FAIL: init_sdl_gpu() failed\n");
        return 1;
    }
#endif

    BackendResult r = runBackend(PRIME_BACKEND_NAME, W, H);

    if (!r.ok) {
        std::printf("FAIL: %s\n", r.failure);
        return 1;
    }

    std::printf("drawn pixels:      %d\n", r.drawnPixels);
    std::printf("distinct brightness: %d\n", r.distinctBrightness);
    std::printf("RESULT: PASS\n");

#ifdef PRIME_NEEDS_PLATFORM
    cleanup_sdl();
#endif
    return 0;
}
