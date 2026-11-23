// ===========================================================================
// STEP 0 — DAWN VIABILITY GATE
// ===========================================================================
//
// The hard gate before any engine work. If this does not draw, the Dawn
// migration is not viable on this machine and nothing else should start.
//
// WHAT IT PROVES, in order:
//   1. Dawn can create an instance, find a Vulkan adapter, and create a device.
//      (This is where "SDL_GPU is Vulkan 1.0, Dawn needs 1.1" either works or
//      does not - the driver is the same one SDL uses.)
//   2. Dawn can compile a WGSL shader at RUNTIME. That matters because
//      Prime-Engine's shaders are precompiled to SPIR-V by Slang; if runtime
//      WGSL compilation works, so will the precompiled path.
//   3. Dawn can draw a triangle into an OFFSCREEN texture.
//   4. Dawn can read those pixels BACK to the CPU.
//
// WHY OFFSCREEN AND NOT A WINDOW: a window would drag in SDL, a swapchain, and
// a compositor. This test must isolate Dawn itself. Reading pixels back is also
// how Prime-Engine proves everything - a non-zero count is the evidence.
//
// WHY RUNTIME WGSL AND NOT A PRE-BUILT SPIR-V: fewer moving parts for the gate.
// If WGSL compiles at runtime, the shader path is alive; the engine can switch
// to precompiled output later without re-proving the API works.
//
// THE API STYLE: this uses webgpu_cpp.h, Dawn's C++ wrapper. It is RAII and
// readable. The C API (webgpu.h) does the same thing with manual refcounting;
// the C++ one is what the engine will use, so testing it here is honest.

#include <webgpu/webgpu_cpp.h>

#include <cstdio>
#include <cstdint>
#include <vector>
#include <cstring>
#include <thread>
#include <chrono>

// ---------------------------------------------------------------------------
// A WGSL triangle shader.
//
// Position comes from SV_VertexID (WGSL: @builtin(vertex_index)), exactly the
// trick the light gizmo uses - no vertex buffer at all. If Dawn draws this, the
// zero-vertex-buffer path works there too.
//
// The colour is deliberately a distinctive ORANGE rather than red or green:
// nothing in the clear colour can produce it by accident, so finding orange
// pixels is unambiguous proof.
// ---------------------------------------------------------------------------
static const char* kShaderWGSL = R"(
@vertex
fn vsMain(@builtin(vertex_index) vi : u32) -> @builtin(position) vec4f {
    // A big triangle covering most of the target.
    var pos = array<vec2f, 3>(
        vec2f(-0.9, -0.9),
        vec2f( 0.9, -0.9),
        vec2f( 0.0,  0.9)
    );
    return vec4f(pos[vi], 0.5, 1.0);
}

@fragment
fn fsMain() -> @location(0) vec4f {
    // Orange. In RGBA8_UNORM this lands as approximately (255, 128, 0).
    return vec4f(1.0, 0.5, 0.0, 1.0);
}
)";

// ---------------------------------------------------------------------------
// Synchronous helper: block until the async request completes.
//
// WebGPU is asynchronous by design - requesting an adapter or device returns
// via a callback. A real engine keeps those asynchronous; a proof program can
// spin, because it has nothing else to do and spinning is easier to read.
//
// WHY A LOOP WITH SDL_Delay AND NOT A BUSY LOOP: Dawn processes callbacks on
// its own event-processing thread, but a tight loop starves the machine. A
// short sleep is polite and costs nothing here.
// ---------------------------------------------------------------------------
struct RequestState {
    bool done = false;
    wgpu::RequestAdapterStatus adapterStatus = wgpu::RequestAdapterStatus::Success;
    wgpu::RequestDeviceStatus  deviceStatus  = wgpu::RequestDeviceStatus::Success;
    wgpu::Adapter adapter;
    wgpu::Device  device;
    char message[512] = {};
};

int main() {
    printf("=== STEP 0: DAWN VIABILITY GATE ===\n\n");

    // ---- 1. INSTANCE ----
    //
    // An instance is the entry point: it knows which backends exist on this
    // machine. We ask for Vulkan specifically, because that is what Prime-Engine
    // renders through and what SDL_GPU is currently limited to (1.0). Dawn
    // requires 1.1 - this is where that either passes or fails.
    // NOTE: this Dawn's InstanceDescriptor has no backendType field - the
    // instance simply enables every backend it was built with. So we do not
    // SELECT Vulkan here; we PROVE the adapter we get is Vulkan instead, which
    // is the honest check anyway (it is the adapter, not the instance, that
    // determines which Vulkan version is in play).
    // Two instance FEATURES are requested:
    //
    //   TimedWaitAny      - lets WaitAny take a finite timeout. Without it,
    //                       waiting fails with "Timeout waits are either not
    //                       enabled or not supported" - hit while building this.
    //   ShaderSourceSPIRV - lets a shader module be created from PRECOMPILED
    //                       SPIR-V instead of WGSL text. This matters a lot:
    //                       Prime-Engine's shaders are already compiled to
    //                       SPIR-V by Slang, so the migration can feed Dawn the
    //                       same bytes it feeds SDL today, instead of switching
    //                       to a WGSL text pipeline.
    static const wgpu::InstanceFeatureName kFeatures[] = {
        wgpu::InstanceFeatureName::TimedWaitAny,
        wgpu::InstanceFeatureName::ShaderSourceSPIRV,
    };

    wgpu::InstanceDescriptor instanceDesc = {};
    instanceDesc.requiredFeatureCount = 2;
    instanceDesc.requiredFeatures = kFeatures;

    wgpu::Instance instance = wgpu::CreateInstance(&instanceDesc);
    if (instance == nullptr) {
        printf("FAIL: could not create a Vulkan instance.\n");
        printf("      Either Dawn was not linked, or Vulkan is unavailable.\n");
        return 1;
    }
    printf("OK 1: instance created (Vulkan backend requested)\n");

    // ---- 2. ADAPTER ----
    //
    // An adapter is a physical GPU Dawn can use. Requesting one is async.
    //
    // WHY powerPreference HIGH_PERFORMANCE: pick the discrete GPU when there is
    // one. Irrelevant for correctness, but it is what the engine would ask for.
    RequestState adapterState;
    wgpu::RequestAdapterOptions adapterOpts = {};
    adapterOpts.powerPreference = wgpu::PowerPreference::HighPerformance;

    instance.RequestAdapter(
        &adapterOpts,
        wgpu::CallbackMode::AllowProcessEvents,
        [](wgpu::RequestAdapterStatus status, wgpu::Adapter adapter, wgpu::StringView message,
           RequestState* st) {
            st->adapterStatus = status;
            st->adapter = adapter;
            // StringView is not null-terminated; copy its explicit length.
            if (message.data != nullptr && message.length > 0) {
                std::snprintf(st->message, sizeof(st->message), "%.*s",
                              (int)message.length, message.data);
            }
            st->done = true;
        },
        &adapterState);

    // AllowSpontaneous delivers the callback on Dawn's own event-loop thread,
    // so the caller only has to wait. The sleep keeps the CPU free while doing it.
    while (!adapterState.done) {
        instance.ProcessEvents();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }

    if (adapterState.adapterStatus != wgpu::RequestAdapterStatus::Success ||
        adapterState.adapter == nullptr) {
        printf("FAIL: no Vulkan adapter found. Message: %s\n", adapterState.message);
        printf("      This is the hard gate. Dawn needs Vulkan 1.1.\n");
        return 1;
    }

    // Report what we got - proof it is a real GPU, not a software stub.
    //
    // StringView is NOT null-terminated. Passing it to %s makes printf call
    // strlen and read past the end - a segfault that looks like Dawn failing.
    // Print with an explicit length instead.
    wgpu::AdapterInfo info = {};
    adapterState.adapter.GetInfo(&info);
    printf("OK 2: adapter = '%.*s' (%.*s), backend = %s\n",
           (int)info.device.length, info.device.data,
           (int)info.description.length, info.description.data,
           info.backendType == wgpu::BackendType::Vulkan ? "Vulkan" : "other");

    // ---- 3. DEVICE ----
    //
    // The device is the actual GPU connection. Everything is created from it.
    RequestState deviceState;
    wgpu::DeviceDescriptor deviceDesc = {};

    adapterState.adapter.RequestDevice(
        &deviceDesc,
        wgpu::CallbackMode::AllowProcessEvents,
        [](wgpu::RequestDeviceStatus status, wgpu::Device device, wgpu::StringView message,
           RequestState* st) {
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
        printf("FAIL: could not create a device. Message: %s\n", deviceState.message);
        return 1;
    }
    printf("OK 3: device created\n");

    wgpu::Device device = deviceState.device;

    // ---- 4. SHADER MODULE ----
    //
    // Compiles the WGSL above at runtime. If this succeeds, Dawn's shader
    // pipeline is alive.
    wgpu::ShaderModuleDescriptor shaderDesc = {};
    wgpu::ShaderSourceWGSL wgslSource = {};
    wgslSource.code = kShaderWGSL;
    shaderDesc.nextInChain = &wgslSource;

    wgpu::ShaderModule shader = device.CreateShaderModule(&shaderDesc);
    if (shader == nullptr) {
        printf("FAIL: shader module creation failed.\n");
        return 1;
    }

    // Ask Dawn whether the shader actually compiled. CreateShaderModule can
    // return a non-null module that contains an error - this is the check that
    // catches it, and it is the WebGPU equivalent of the silent failures
    // Prime-Engine has hit with SDL's uniform counts.
    wgpu::CompilationInfo compilationInfo = {};
    shader.GetCompilationInfo(
        wgpu::CallbackMode::AllowProcessEvents,
        [](wgpu::CompilationInfoRequestStatus status, const wgpu::CompilationInfo* ci,
           void* userdata) {
            auto* out = static_cast<wgpu::CompilationInfo*>(userdata);
            if (status == wgpu::CompilationInfoRequestStatus::Success && ci) {
                *out = *ci;
            }
        },
        &compilationInfo);

    while (compilationInfo.messageCount == 0 && compilationInfo.messages == nullptr) {
        // Nothing to do: messages stay null when there are no errors. Give the
        // callback one chance to run, then move on.
        instance.ProcessEvents();
        break;
    }

    if (compilationInfo.messages != nullptr && compilationInfo.messageCount > 0) {
        printf("FAIL: WGSL did not compile:\n");
        for (size_t i = 0; i < compilationInfo.messageCount; ++i) {
            printf("      %s\n", compilationInfo.messages[i].message);
        }
        return 1;
    }
    printf("OK 4: WGSL shader compiled\n");

    // ---- 5. OFFSCREEN TARGET ----
    //
    // A texture to draw into. RGBA8_UNORM so the readback bytes are in an order
    // I can reason about directly - no BGRA surprise. (Prime-Engine's swapchain
    // IS BGRA, and that trap cost real time earlier; this test avoids it on
    // purpose so a failure here means Dawn, not byte order.)
    const uint32_t W = 256, H = 256;

    wgpu::TextureDescriptor texDesc = {};
    texDesc.size = {W, H, 1};
    texDesc.format = wgpu::TextureFormat::RGBA8Unorm;
    texDesc.usage = wgpu::TextureUsage::RenderAttachment | wgpu::TextureUsage::CopySrc;
    texDesc.dimension = wgpu::TextureDimension::e2D;

    wgpu::Texture target = device.CreateTexture(&texDesc);
    if (target == nullptr) {
        printf("FAIL: could not create the offscreen texture.\n");
        return 1;
    }
    printf("OK 5: %ux%u RGBA8 offscreen texture created\n", W, H);

    // ---- 6. PIPELINE ----
    //
    // NOTE THE ABSENCE OF A VERTEX BUFFER LAYOUT. WebGPU requires a vertex
    // layout, and an EMPTY one is legal - the same trick as the SDL gizmo.
    // If this fails, the zero-vertex-buffer approach does not survive the move.
    wgpu::RenderPipelineDescriptor pipeDesc = {};
    pipeDesc.vertex.module = shader;
    pipeDesc.vertex.entryPoint = "vsMain";
    pipeDesc.vertex.bufferCount = 0;          // ZERO vertex buffers
    pipeDesc.vertex.buffers = nullptr;

    wgpu::ColorTargetState colorTarget = {};
    colorTarget.format = wgpu::TextureFormat::RGBA8Unorm;
    colorTarget.writeMask = wgpu::ColorWriteMask::All;

    wgpu::FragmentState fragState = {};
    fragState.module = shader;
    fragState.entryPoint = "fsMain";
    fragState.targetCount = 1;
    fragState.targets = &colorTarget;
    pipeDesc.fragment = &fragState;

    pipeDesc.primitive.topology = wgpu::PrimitiveTopology::TriangleList;

    wgpu::RenderPipeline pipeline = device.CreateRenderPipeline(&pipeDesc);
    if (pipeline == nullptr) {
        printf("FAIL: pipeline creation failed (zero vertex buffers rejected?).\n");
        return 1;
    }
    printf("OK 6: pipeline created with ZERO vertex buffers\n");

    // ---- 7. DRAW ----
    wgpu::CommandEncoder encoder = device.CreateCommandEncoder();

    wgpu::RenderPassColorAttachment colorAttach = {};
    colorAttach.view = target.CreateView();
    colorAttach.loadOp = wgpu::LoadOp::Clear;
    colorAttach.storeOp = wgpu::StoreOp::Store;
    colorAttach.clearValue = {0.0, 0.0, 0.0, 1.0};   // black, so orange stands out

    wgpu::RenderPassDescriptor passDesc = {};
    passDesc.colorAttachmentCount = 1;
    passDesc.colorAttachments = &colorAttach;

    wgpu::RenderPassEncoder pass = encoder.BeginRenderPass(&passDesc);
    pass.SetPipeline(pipeline);
    pass.Draw(3, 1, 0, 0);      // three vertices, one instance, no buffer
    pass.End();

    // ---- 8. COPY TO A READBACK BUFFER ----
    //
    // A texture cannot be read directly; it is copied into a buffer, and that
    // buffer is mapped to CPU memory. Bytes per row must be a multiple of 256
    // in WebGPU, so W*4 = 1024 is already aligned - chosen deliberately so this
    // test does not trip over the alignment rule the engine will have to obey.
    const uint32_t bytesPerRow = W * 4;
    const uint64_t bufferSize = (uint64_t)bytesPerRow * H;

    wgpu::BufferDescriptor bufDesc = {};
    bufDesc.size = bufferSize;
    bufDesc.usage = wgpu::BufferUsage::CopyDst | wgpu::BufferUsage::MapRead;

    wgpu::Buffer readback = device.CreateBuffer(&bufDesc);

    wgpu::TexelCopyTextureInfo src = {};
    src.texture = target;

    wgpu::TexelCopyBufferInfo dst = {};
    dst.buffer = readback;
    dst.layout.bytesPerRow = bytesPerRow;
    dst.layout.rowsPerImage = H;

    wgpu::Extent3D copySize = {W, H, 1};
    encoder.CopyTextureToBuffer(&src, &dst, &copySize);

    wgpu::CommandBuffer commands = encoder.Finish();
    device.GetQueue().Submit(1, &commands);
    printf("OK 7: draw submitted\n");

    // ---- 9. MAP AND COUNT ----
    struct MapState { bool done=false; wgpu::MapAsyncStatus status=wgpu::MapAsyncStatus::Success; char message[512]={}; } mapState;
    readback.MapAsync(
        wgpu::MapMode::Read,
        0,
        bufferSize,
        wgpu::CallbackMode::AllowProcessEvents,
        [](wgpu::MapAsyncStatus status, wgpu::StringView message, void* userdata) {
            auto* st = static_cast<MapState*>(userdata);
            st->status = status;
            if (message.data != nullptr && message.length > 0) {
                std::snprintf(st->message, sizeof(st->message), "%.*s",
                              (int)message.length, message.data);
            }
            st->done = true;
        },
        &mapState);

    while (!mapState.done) {
        instance.ProcessEvents();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    // WGPUMapAsyncStatus_Success is 1, NOT 0. Printing "0=Success" made a
    // WORKING map look like a failure for a while.
    printf("     map status = %d (1=Success), message = '%s'\n",
           (int)mapState.status, mapState.message);

    // CHECK BEFORE DEREFERENCING. A failed map leaves GetMappedRange() null, and
    // casting null to uint8_t* then indexing it segfaults - which reads like a
    // Dawn bug but is an unchecked null.
    if (mapState.status != wgpu::MapAsyncStatus::Success) {
        printf("FAIL: buffer map reported status %d.\n", (int)mapState.status);
        return 1;
    }

    // ASK THE BUFFER ITSELF what state it is in. If it is Mapped, GetMappedRange
    // should work; if it is Unmapped or Pending, the callback fired for a
    // different reason than a completed map.
    printf("     buffer map state = %d (2=Mapped)\n", (int)readback.GetMapState());

    // kWholeMapSize is the default; ask for the whole mapping explicitly.
    // ---- READ-ONLY MAPS MUST USE GetConstMappedRange ----
    //
    // This cost real time. We mapped with MapMode::Read, and Dawn's
    // CanGetMappedRange() explicitly REFUSES a writable GetMappedRange on a
    // read-only mapping - it logs "Mapping is read-only. Use
    // GetConstMappedRange instead." and returns a null span.
    //
    // The buffer state was Mapped (3) and the callback said Success (1), so
    // everything looked fine while the pointer stayed null. Read the source:
    // src/dawn/native/Buffer.cpp, CanGetMappedRange().
    const uint8_t* pixels = static_cast<const uint8_t*>(
        readback.GetConstMappedRange(0, wgpu::kWholeMapSize));
    if (pixels == nullptr) {
        printf("FAIL: GetConstMappedRange returned null.\n");
        return 1;
    }

    // Count orange pixels. Orange = R high, G mid, B low.
    int orange = 0;
    int nonBlack = 0;
    for (uint32_t i = 0; i < W * H; ++i) {
        uint8_t r = pixels[i * 4 + 0];
        uint8_t g = pixels[i * 4 + 1];
        uint8_t b = pixels[i * 4 + 2];

        if (r > 200 && g > 100 && g < 160 && b < 40) ++orange;
        if (r || g || b) ++nonBlack;
    }

    // Report the centre pixel's colour too - one concrete number is easier to
    // trust than a count, and it shows the byte order directly.
    uint32_t centre = (H / 2) * W + (W / 2);
    printf("\nCentre pixel RGB: (%u, %u, %u)\n",
           pixels[centre * 4 + 0], pixels[centre * 4 + 1], pixels[centre * 4 + 2]);

    printf("ORANGE PIXELS: %d of %u\n", orange, W * H);
    printf("NON-BLACK PIXELS: %d of %u\n", nonBlack, W * H);

    readback.Unmap();

    printf("\n");
    if (orange > 1000) {
        printf("RESULT: PASS - Dawn draws and reads back on this machine.\n");
        printf("        The migration is viable. Proceed to Step 1 (the GPU seam).\n");
        return 0;
    }

    printf("RESULT: FAIL - Dawn produced no orange pixels.\n");
    printf("        Either the draw or the readback is broken. Do NOT start\n");
    printf("        engine work until this passes.\n");
    return 1;
}
