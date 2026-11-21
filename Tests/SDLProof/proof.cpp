#include <SDL3/SDL.h>
#include <cstdio>
#include <cstring>
#include <vector>

// Standalone SDL3 GPU triangle. No engine code involved: this exists to prove
// the platform path (window -> device -> pipeline -> buffers -> present) works
// before anything in Engine/ is touched.

static std::vector<Uint8> readFile(const char* path){
    FILE* f = fopen(path, "rb");
    if (!f){ printf("cannot open %s\n", path); exit(1); }
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    std::vector<Uint8> buf(n);
    fread(buf.data(), 1, n, f); fclose(f);
    return buf;
}

int main(){
    SDL_Init(SDL_INIT_VIDEO);

    SDL_GPUDevice* dev = SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_SPIRV, true, "vulkan");
    if (!dev){ printf("device: %s\n", SDL_GetError()); return 1; }
    printf("driver = %s\n", SDL_GetGPUDeviceDriver(dev));

    SDL_Window* win = SDL_CreateWindow("SDL3 GPU triangle", 500, 500, 0);
    if (!SDL_ClaimWindowForGPUDevice(dev, win)){ printf("claim: %s\n", SDL_GetError()); return 1; }

    // --- shaders ---
    auto vsCode = readFile("tri_vs.spv");
    auto fsCode = readFile("tri_fs.spv");

    SDL_GPUShaderCreateInfo vsInfo = {};
    vsInfo.code = vsCode.data();
    vsInfo.code_size = vsCode.size();
    vsInfo.entrypoint = "main";
    vsInfo.format = SDL_GPU_SHADERFORMAT_SPIRV;
    vsInfo.stage = SDL_GPU_SHADERSTAGE_VERTEX;
    vsInfo.num_uniform_buffers = 1;   // GlobalParams block
    SDL_GPUShader* vs = SDL_CreateGPUShader(dev, &vsInfo);
    if (!vs){ printf("vs: %s\n", SDL_GetError()); return 1; }

    SDL_GPUShaderCreateInfo fsInfo = {};
    fsInfo.code = fsCode.data();
    fsInfo.code_size = fsCode.size();
    fsInfo.entrypoint = "main";
    fsInfo.format = SDL_GPU_SHADERFORMAT_SPIRV;
    fsInfo.stage = SDL_GPU_SHADERSTAGE_FRAGMENT;
    SDL_GPUShader* fs = SDL_CreateGPUShader(dev, &fsInfo);
    if (!fs){ printf("fs: %s\n", SDL_GetError()); return 1; }
    printf("shaders created\n");

    // --- pipeline ---
    SDL_GPUVertexBufferDescription vbd = {};
    vbd.slot = 0;
    vbd.pitch = 3 * sizeof(float);       // vec3 position
    vbd.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;

    SDL_GPUVertexAttribute attr = {};
    attr.location = 0;                    // matches OpDecorate Location 0
    attr.buffer_slot = 0;
    attr.format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3;
    attr.offset = 0;

    SDL_GPUGraphicsPipelineCreateInfo pipe = {};
    pipe.vertex_shader = vs;
    pipe.fragment_shader = fs;
    pipe.vertex_input_state.vertex_buffer_descriptions = &vbd;
    pipe.vertex_input_state.num_vertex_buffers = 1;
    pipe.vertex_input_state.vertex_attributes = &attr;
    pipe.vertex_input_state.num_vertex_attributes = 1;
    pipe.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;

    pipe.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    pipe.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    pipe.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;

    pipe.multisample_state.sample_count = SDL_GPU_SAMPLECOUNT_1;

    pipe.target_info.num_color_targets = 1;
    SDL_GPUColorTargetDescription ct = {};
    ct.format = SDL_GetGPUSwapchainTextureFormat(dev, win);
    printf("swapchain format = %d\n", (int)ct.format);
    pipe.target_info.color_target_descriptions = &ct;

    SDL_GPUGraphicsPipeline* pipeline = SDL_CreateGPUGraphicsPipeline(dev, &pipe);
    if (!pipeline){ printf("pipeline: %s\n", SDL_GetError()); return 1; }
    printf("pipeline created\n");

    SDL_ReleaseGPUShader(dev, vs);
    SDL_ReleaseGPUShader(dev, fs);

    // --- vertex buffer: same 3D triangle the engine uses ---
    float verts[] = {
         0.0f,  0.5f,  0.0f,
         0.5f, -0.5f,  0.5f,
        -0.5f, -0.5f, -0.5f,
    };
    SDL_GPUBufferCreateInfo bci = {};
    bci.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
    bci.size = sizeof(verts);
    SDL_GPUBuffer* vbuf = SDL_CreateGPUBuffer(dev, &bci);
    if (!vbuf){ printf("vbuf: %s\n", SDL_GetError()); return 1; }

    SDL_GPUTransferBufferCreateInfo tbci = {};
    tbci.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    tbci.size = sizeof(verts);
    SDL_GPUTransferBuffer* tbuf = SDL_CreateGPUTransferBuffer(dev, &tbci);
    void* map = SDL_MapGPUTransferBuffer(dev, tbuf, false);
    memcpy(map, verts, sizeof(verts));
    SDL_UnmapGPUTransferBuffer(dev, tbuf);

    SDL_GPUCommandBuffer* up = SDL_AcquireGPUCommandBuffer(dev);
    SDL_GPUCopyPass* cp = SDL_BeginGPUCopyPass(up);
    SDL_GPUTransferBufferLocation src = { tbuf, 0 };
    SDL_GPUBufferRegion dst = { vbuf, 0, (Uint32)sizeof(verts) };
    SDL_UploadToGPUBuffer(cp, &src, &dst, true);
    SDL_EndGPUCopyPass(cp);
    SDL_SubmitGPUCommandBuffer(up);
    SDL_ReleaseGPUTransferBuffer(dev, tbuf);
    printf("vertex buffer uploaded\n");

    // --- offscreen target so we can PROVE pixels ---
    // Swapchain textures are usually not readable; render to our own texture.
    SDL_GPUTextureCreateInfo tci = {};
    tci.type = SDL_GPU_TEXTURETYPE_2D;
    tci.format = SDL_GetGPUSwapchainTextureFormat(dev, win);
    tci.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
    tci.width = 500; tci.height = 500;
    tci.layer_count_or_depth = 1;
    tci.num_levels = 1;
    SDL_GPUTexture* offscreen = SDL_CreateGPUTexture(dev, &tci);
    if (!offscreen){ printf("offscreen: %s\n", SDL_GetError()); return 1; }
    printf("offscreen texture created\n");

    // --- frame ---
    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(dev);
    SDL_GPUTexture* swap = nullptr;
    if (!SDL_AcquireGPUSwapchainTexture(cmd, win, &swap, nullptr, nullptr)){
        printf("swapchain: %s\n", SDL_GetError()); return 1;
    }

    // mvp: identity is fine for a raw clip-space triangle.
    float mvp[16] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};

    // One pass per target. The pipeline declares ONE colour target, so a pass
    // with two targets is a mismatch and the draw silently produces nothing.
    SDL_GPUBufferBinding binding = { vbuf, 0 };

    SDL_GPUColorTargetInfo offTarget = {};
    offTarget.texture = offscreen;
    offTarget.clear_color = {0.0f, 0.3f, 0.4f, 1.0f};
    offTarget.load_op = SDL_GPU_LOADOP_CLEAR;
    offTarget.store_op = SDL_GPU_STOREOP_STORE;
    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &offTarget, 1, nullptr);
    SDL_PushGPUVertexUniformData(cmd, 0, mvp, sizeof(mvp));
    SDL_BindGPUGraphicsPipeline(pass, pipeline);
    SDL_BindGPUVertexBuffers(pass, 0, &binding, 1);
    SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
    SDL_EndGPURenderPass(pass);
    printf("after offscreen draw: sdl err = '%s'\n", SDL_GetError());

    SDL_GPUColorTargetInfo swapTarget = {};
    swapTarget.texture = swap;
    swapTarget.clear_color = {0.0f, 0.3f, 0.4f, 1.0f};
    swapTarget.load_op = SDL_GPU_LOADOP_CLEAR;
    swapTarget.store_op = SDL_GPU_STOREOP_STORE;
    SDL_GPURenderPass* pass2 = SDL_BeginGPURenderPass(cmd, &swapTarget, 1, nullptr);
    SDL_BindGPUGraphicsPipeline(pass2, pipeline);
    SDL_BindGPUVertexBuffers(pass2, 0, &binding, 1);
    SDL_DrawGPUPrimitives(pass2, 3, 1, 0, 0);
    SDL_EndGPURenderPass(pass2);

    // --- download the offscreen texture back to CPU ---
    Uint32 pixelBytes = 500 * 500 * 4;
    SDL_GPUTransferBufferCreateInfo rbci = {};
    rbci.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
    rbci.size = pixelBytes;
    SDL_GPUTransferBuffer* rbuf = SDL_CreateGPUTransferBuffer(dev, &rbci);

    SDL_GPUCopyPass* dl = SDL_BeginGPUCopyPass(cmd);
    SDL_GPUTextureRegion region = {};
    region.texture = offscreen;
    region.w = 500; region.h = 500; region.d = 1;
    SDL_GPUTextureTransferInfo dstT = {};
    dstT.transfer_buffer = rbuf;
    dstT.offset = 0;
    SDL_DownloadFromGPUTexture(dl, &region, &dstT);
    SDL_EndGPUCopyPass(dl);

    SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
    SDL_WaitForGPUFences(dev, true, &fence, 1);
    SDL_ReleaseGPUFence(dev, fence);

    Uint8* pixels = (Uint8*)SDL_MapGPUTransferBuffer(dev, rbuf, false);
    // Background is the clear colour 0,76,102. Count anything else.
    // Vulkan swapchain format is BGRA: byte order is B,G,R,A.
    int lit = 0, total = 500*500;
    for (int i = 0; i < total; i++) {
        Uint8 b = pixels[i*4+0], g = pixels[i*4+1], r = pixels[i*4+2];
        if (!(r == 0 && g == 76 && b == 102)) lit++;
    }
    // Sample the centre pixel explicitly.
    int cx = 250, cy = 250;
    Uint8* c = pixels + ((cy*500)+cx)*4;
    // Histogram of distinct colours: tells us whether white exists at all.
    int hist[8] = {0};
    for (int i = 0; i < total; i++) {
        Uint8 b = pixels[i*4+0], g = pixels[i*4+1], r = pixels[i*4+2];
        if (r > 200 && g > 200 && b > 200) hist[0]++;   // white = triangle
        else if (r == 0 && g == 76 && b == 102) hist[1]++; // bg
        else hist[2]++;                                  // other
    }
    printf("hist: white=%d bg=%d other=%d\n", hist[0], hist[1], hist[2]);
    printf("PIXEL PROOF: %d non-background px of %d\n", lit, total);
    printf("centre pixel (BGRA) = B=%d G=%d R=%d A=%d\n", c[0], c[1], c[2], c[3]);
    SDL_UnmapGPUTransferBuffer(dev, rbuf);
    SDL_ReleaseGPUTransferBuffer(dev, rbuf);
    printf("frame submitted\n");

    // Present and keep the window up briefly so the compositor shows it.
    for (int i = 0; i < 40; i++) {
        SDL_GPUCommandBuffer* c2 = SDL_AcquireGPUCommandBuffer(dev);
        SDL_GPUTexture* s2 = nullptr;
        if (SDL_AcquireGPUSwapchainTexture(c2, win, &s2, nullptr, nullptr) && s2){
            SDL_GPUColorTargetInfo t2 = {};
            t2.texture = s2;
            t2.clear_color = {0.0f, 0.3f, 0.4f, 1.0f};
            t2.load_op = SDL_GPU_LOADOP_CLEAR;
            t2.store_op = SDL_GPU_STOREOP_STORE;
            SDL_GPURenderPass* p2 = SDL_BeginGPURenderPass(c2, &t2, 1, nullptr);
            SDL_BindGPUGraphicsPipeline(p2, pipeline);
            SDL_BindGPUVertexBuffers(p2, 0, &binding, 1);
            SDL_DrawGPUPrimitives(p2, 3, 1, 0, 0);
            SDL_EndGPURenderPass(p2);
        }
        SDL_SubmitGPUCommandBuffer(c2);
        SDL_Delay(16);
    }
    printf("40 frames presented\n");

    SDL_WaitForGPUIdle(dev);
    SDL_ReleaseGPUBuffer(dev, vbuf);
    SDL_ReleaseGPUGraphicsPipeline(dev, pipeline);
    SDL_ReleaseWindowFromGPUDevice(dev, win);
    SDL_DestroyWindow(win);
    SDL_DestroyGPUDevice(dev);
    SDL_Quit();
    printf("OK\n");
    return 0;
}
