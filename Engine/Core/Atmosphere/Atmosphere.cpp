
#include "Atmosphere.hpp"
#include <cstdint>
#include <cinttypes>
#include <cstdlib>
#include <cstring>
// For reading the compiled SPIR-V into memory.
#include <fstream>
#include <vector>
// For SDL_GetWindowSize, used to rebuild a stale swapchain at the real size.
#include <SDL3/SDL_video.h>
// PRIME_TRACE: per-stage frame timings (the switch is in PresentWindow).
#include <chrono>

namespace Prime::Atmosphere {

    bool C::Initialize() {
        Prime::OS::IO::O::log("Atmosphere", "Initialize", "Atmosphere Initializing");
        if (!Enumerate()) return false;
        return CreateDevice();
    }
    
    void C::Deinitialize() {
        // Destroy the device before the singleton dies. Guarded: Deinitialize
        // also runs on a failed init, when there is nothing to destroy.
        if (device) {
            // The dynamic vector/text vertex buffers are owned here, not by a target.
            if (vectorBuffer) core.DestroyBuffer(vectorBuffer);
            vectorBuffer = nullptr;
            vectorBufferCapacity = 0;
            if (textVertexBuffer) core.DestroyBuffer(textVertexBuffer);
            textVertexBuffer = nullptr;
            textVertexBufferCapacity = 0;

            // Textures: the pool owns the descriptor sets, so it goes first;
            // then the views and textures; the sampler and layout last.
            if (texturePool) core.DestroyDescriptorPool(texturePool);
            texturePool = nullptr;
            for (auto& pair : textureResources) {
                TextureResource& r = pair.second;
                if (r.view) core.DestroyDescriptor(r.view);
                if (r.texture) core.DestroyTexture(r.texture);
            }
            textureResources.clear();
            textTextureId = 0;
            if (textSampler) core.DestroyDescriptor(textSampler);
            textSampler = nullptr;
            if (textLayout) core.DestroyPipelineLayout(textLayout);
            textLayout = nullptr;

            nri::nriDestroyDevice(device);
            device = nullptr;
            Prime::OS::IO::O::log("Atmosphere", "Deinitialize", "Device destroyed");
        }
    }

    // Creates the logical device on the adapter Enumerate() chose.
    //
    // The adapter is passed as a POINTER to the descriptor that was picked -
    // nriCreateDevice otherwise takes the first compatible adapter, which is
    // how llvmpipe ends up chosen on a machine that has a discrete GPU.
    bool C::CreateDevice() {
        if (chosenAdapter == UINT32_MAX) {
            OS::IO::O::log("Atmosphere", "CreateDevice", "No adapter chosen");
            return false;
        }

        nri::DeviceCreationDesc desc = {};
        desc.graphicsAPI = nri::GraphicsAPI::VK;
        desc.adapterDesc = &aDesc[chosenAdapter];

        // NRI's own validation layer. Slow, but it is the thing that names a
        // silent bug instead of letting it become a wrong picture - keep it on.
        desc.enableNRIValidation = true;

        // Register slots for the four descriptor kinds. Zeroed, all four would
        // sit at register 0 and collide the moment two kinds are used in one
        // pipeline layout. Distinct, ascending values are the convention NRI's
        // own samples use.
        desc.vkBindingOffsets.sRegister = 0;   // samplers
        desc.vkBindingOffsets.tRegister = 1;   // SRVs
        desc.vkBindingOffsets.bRegister = 2;   // constant buffers
        desc.vkBindingOffsets.uRegister = 3;   // UAVs

        // One GRAPHICS queue is created by default, so queueFamilyNum stays 0.

        nri::Result result = nri::nriCreateDevice(desc, device);
        if (result != nri::Result::SUCCESS) {
            OS::IO::O::log("Atmosphere", "CreateDevice", "nriCreateDevice failed ('%d')", (int)result);
            device = nullptr;
            return false;
        }

        OS::IO::O::log("Atmosphere", "CreateDevice", "Device created on '%s'", aDesc[chosenAdapter].name);

        // ---- interfaces ---------------------------------------------------
        // nriGetInterface is how NRI hands out its function tables. Fetch both
        // ONCE here and reuse: the call is not free, and the tables never change
        // for a live device.
        //
        // Fetched now, at device creation, and not later: a swapchain needs
        // swapChainApi before it can be made, and the queue has to come from
        // core before any present.
        if (nri::nriGetInterface(*device, NRI_INTERFACE(nri::CoreInterface), &core)
                != nri::Result::SUCCESS) {
            OS::IO::O::log("Atmosphere", "CreateDevice", "CoreInterface not available");
            nri::nriDestroyDevice(device);
            device = nullptr;
            return false;
        }

        if (nri::nriGetInterface(*device, NRI_INTERFACE(nri::SwapChainInterface), &swapChainApi)
                != nri::Result::SUCCESS) {
            OS::IO::O::log("Atmosphere", "CreateDevice", "SwapChainInterface not available");
            nri::nriDestroyDevice(device);
            device = nullptr;
            return false;
        }

        // The one GRAPHICS queue the device created by default. A swapchain
        // presents on it, so it is fetched here and held for the lifetime of
        // the device - owned by the device, never destroyed here.
        if (core.GetQueue(*device, nri::QueueType::GRAPHICS, 0, queue) != nri::Result::SUCCESS) {
            OS::IO::O::log("Atmosphere", "CreateDevice", "No GRAPHICS queue");
            nri::nriDestroyDevice(device);
            device = nullptr;
            return false;
        }

        return true;
    }

    bool C::Enumerate() {

        uint32_t adapterCount = aDescriptionCount;

        nri::Result result = nri::nriEnumerateAdapters(aDesc, adapterCount, nri::GraphicsAPI::VK);
        
        if (result == nri::Result::OUT_OF_MEMORY) {
            OS::IO::O::log("Atmosphere", "Enumerate", "Need '%u' adapters, have '%d'", adapterCount, aDescriptionCount);
            return false;
        }

        if (result != nri::Result::SUCCESS) {
            OS::IO::O::log("Atmosphere", "Enumerate", "nriEnumerateAdapters failed ('%d')", (int)result);
            return false;
        }

        // Selection is by ARCHITECTURE first, VRAM only as a tie-break.
        // VRAM alone picks wrong: measured on this machine llvmpipe reports
        // 32.6 GB (it counts shared system memory) against the 5080's real
        // 17.0 GB, so a biggest-VRAM rule lands on the SOFTWARE renderer.
        // Architecture is the honest signal - NRI fills it from
        // VkPhysicalDeviceProperties::deviceType, and the probe confirmed
        // DISCRETE for the 5080, INTEGRATED for the iGPU, SOFTWARE for llvmpipe.
        //
        // Rank, best first: DISCRETE > INTEGRATED > VIRTUAL > SOFTWARE > UNKNOWN.
        // VIRTUAL above SOFTWARE because a remote-desktop GPU still has real
        // hardware behind it; SOFTWARE is the last resort that always exists.
        static auto rank = [](nri::Architecture a) -> uint32_t {
            switch (a) {
                case nri::Architecture::DISCRETE:   return 4;
                case nri::Architecture::INTEGRATED: return 3;
                case nri::Architecture::VIRTUAL:    return 2;
                case nri::Architecture::SOFTWARE:   return 1;
                default:                            return 0;
            }
        };

        uint32_t bestRank = 0;
        uint64_t bestVram = 0;
        for (uint32_t i = 0; i < adapterCount; i++) {
            bool real = (aDesc[i].supportedGraphicsAPIs & nri::GraphicsAPI::VK) != 0;
            // PRIu64 is the portable format for a uint64_t, so the argument
            // needs no cast. %llu would work but only because uint64_t happens
            // to be unsigned long long on this target - on a platform where it
            // is unsigned long, %llu reads the wrong width.
            OS::IO::O::log("Atmosphere", "Enumerate", "(%u) '%s' vram=%" PRIu64 " api=0x%x arch=%u %s", i, aDesc[i].name, aDesc[i].videoMemorySize, (unsigned)aDesc[i].supportedGraphicsAPIs, (unsigned)aDesc[i].architecture, real ? "USE" : "skip (no VK bit)");
        
            if (!real) continue;

            // Strictly greater, so the FIRST adapter of the best class wins and
            // a tie is broken by VRAM rather than by array order.
            uint32_t r = rank(aDesc[i].architecture);
            if (r > bestRank || (r == bestRank && aDesc[i].videoMemorySize > bestVram)) {
                bestRank = r;
                bestVram = aDesc[i].videoMemorySize;
                chosenAdapter = i;
            }
        }

        if (chosenAdapter == UINT32_MAX) {
            OS::IO::O::log("Atmosphere", "Enumerate", "No Vulkan adapter found");
            return false;
        }

        // Name the winner explicitly. The per-adapter lines above only say which
        // ones were ELIGIBLE, so without this the actual pick has to be inferred
        // from the ranking rule - and a wrong pick then shows up much later as a
        // slow frame or a crash, not here.
        OS::IO::O::log("Atmosphere", "Enumerate", "Chosen adapter [%u] '%s'",
                       chosenAdapter, aDesc[chosenAdapter].name);

        return true;

    }

    // -----------------------------------------------------------------------
    // Presentation. Called AFTER Panes has made a window - Initialize runs
    // first, when no window exists yet, so this cannot live there.
    // -----------------------------------------------------------------------

    // Builds one swapchain on one window, plus the two semaphores its
    // acquire/present pair needs.
    bool C::CreateSwapChain(Surface& s, void* display, void* surface,
                            uint64_t x11Window, int kind, uint32_t width, uint32_t height) {
        nri::SwapChainDesc desc = {};
        desc.queue = queue;
        desc.width = (nri::Dim_t)width;
        desc.height = (nri::Dim_t)height;
        // Three images: one being presented, one being drawn, one spare. Two is
        // the minimum that does not stall; three is the usual choice.
        desc.textureNum = 3;
        // 8-bit sRGB, which is what a normal desktop window is. The 16-bit and
        // HDR formats need a matching swapchain format on the surface.
        desc.format = nri::SwapChainFormat::BT709_G22_8BIT;
        // ---- present mode -------------------------------------------------
        // VSYNC for no tearing, PLUS LATEST_READY, and the pair is not
        // decoration - plain VSYNC alone ran at 1 fps here.
        //
        // VSYNC picks FIFO, where an image is only handed back at the vblank
        // the compositor actually composites. On this XWayland/mutter setup
        // that stalled: the three images were never returned, so every acquire
        // sat out NRI's NRI_TIMEOUT_PRESENT (1000ms) and still reported
        // SUCCESS - VK_TIMEOUT is +2, and NRI only fails on negatives. One
        // frame per second, with nothing logged anywhere.
        //
        // LATEST_READY makes NRI ask for FIFO_LATEST_READY instead: still
        // queued and tear-free, but the newest ready image is taken at vblank
        // rather than each present being held for its own vblank. It silently
        // falls back to FIFO when the device lacks the feature, so this is safe
        // on hardware that cannot do it.
        //
        // MEASURED, 8s each on the same build, acquire time per frame:
        //   VSYNC alone          17 frames, 12 acquires at 984ms, images stuck
        //   NONE (uncapped)     460 frames,  0 acquires timed out
        //   VSYNC|LATEST_READY  457 frames,  0 acquires timed out
        // LATEST_READY matches uncapped's speed while keeping vsync.
        desc.flags = nri::SwapChainBits::VSYNC | nri::SwapChainBits::LATEST_READY;

        // Only one window entity may be filled, chosen by the kind Panes
        // recorded. The fields are plain void*/uint64_t, so no Xlib or
        // wayland-client type is needed here either.
        if (kind == 0) {
            desc.window.wayland.display = display;
            desc.window.wayland.surface = surface;
        } else {
            desc.window.x11.dpy = display;
            desc.window.x11.window = x11Window;
        }

        // A semaphore per direction, created with the special SWAPCHAIN_SEMAPHORE
        // initial value that makes them BINARY semaphores - acquire signals when
        // an image is ready, release signals when presenting it is done.
        nri::FenceDesc fenceDesc = {};
        fenceDesc.initialValue = nri::SWAPCHAIN_SEMAPHORE;

        if (core.CreateFence(*device, fenceDesc, s.acquireSemaphore) != nri::Result::SUCCESS) {
            OS::IO::O::log("Atmosphere", "CreateSwapChain", "acquire semaphore failed");
            return false;
        }
        if (core.CreateFence(*device, fenceDesc, s.releaseSemaphore) != nri::Result::SUCCESS) {
            OS::IO::O::log("Atmosphere", "CreateSwapChain", "release semaphore failed");
            core.DestroyFence(s.acquireSemaphore);
            s.acquireSemaphore = nullptr;
            return false;
        }

        nri::Result result = swapChainApi.CreateSwapChain(*device, desc, s.swapChain);
        if (result != nri::Result::SUCCESS) {
            OS::IO::O::log("Atmosphere", "CreateSwapChain", "CreateSwapChain failed ('%d')", (int)result);
            core.DestroyFence(s.acquireSemaphore);
            core.DestroyFence(s.releaseSemaphore);
            s.acquireSemaphore = s.releaseSemaphore = nullptr;
            s.swapChain = nullptr;
            return false;
        }

        // ---- per-window recording objects ---------------------------------
        // A command allocator owns the memory a command buffer records into.
        // Allocated once per window and reset every frame, not re-created.
        // ONLY IF ABSENT: a rebuild calls this again, and re-creating them
        // would leak the old ones and pay an allocation per resize step.
        // Neither is size-bound, so both survive a rebuild.
        if (!s.commandBuffer) {
            if (core.CreateCommandAllocator(*queue, s.commandAllocator) != nri::Result::SUCCESS) {
                OS::IO::O::log("Atmosphere", "CreateSwapChain", "command allocator failed");
                swapChainApi.DestroySwapChain(s.swapChain);
                core.DestroyFence(s.acquireSemaphore);
                core.DestroyFence(s.releaseSemaphore);
                s.acquireSemaphore = s.releaseSemaphore = nullptr;
                s.swapChain = nullptr;
                return false;
            }
            if (core.CreateCommandBuffer(*s.commandAllocator, s.commandBuffer) != nri::Result::SUCCESS) {
                OS::IO::O::log("Atmosphere", "CreateSwapChain", "command buffer failed");
                core.DestroyCommandAllocator(s.commandAllocator);
                swapChainApi.DestroySwapChain(s.swapChain);
                core.DestroyFence(s.acquireSemaphore);
                core.DestroyFence(s.releaseSemaphore);
                s.commandAllocator = nullptr;
                s.acquireSemaphore = s.releaseSemaphore = nullptr;
                s.swapChain = nullptr;
                return false;
            }
        }

        // The host fence that tells us when the GPU has finished a frame.
        // initialValue 0 makes it a normal (non-swapchain) fence: it is waited
        // on with an increasing value, not signalled as a binary semaphore.
        //
        // ONLY IF ABSENT. A rebuild calls this again, and re-creating the fence
        // restarts it at 0 while frameValue is already 1 - so the next Wait
        // targets a value that never arrives and times out. Keeping the existing
        // fence across rebuilds keeps the two in step; frameValue only resets
        // when the fence is genuinely new.
        if (!s.frameFence) {
            nri::FenceDesc frameFenceDesc = {};
            if (core.CreateFence(*device, frameFenceDesc, s.frameFence) != nri::Result::SUCCESS) {
                OS::IO::O::log("Atmosphere", "CreateSwapChain", "frame fence failed");
                core.DestroyCommandBuffer(s.commandBuffer);
                core.DestroyCommandAllocator(s.commandAllocator);
                swapChainApi.DestroySwapChain(s.swapChain);
                core.DestroyFence(s.acquireSemaphore);
                core.DestroyFence(s.releaseSemaphore);
                s.commandBuffer = nullptr;
                s.commandAllocator = nullptr;
                s.acquireSemaphore = s.releaseSemaphore = nullptr;
                s.swapChain = nullptr;
                return false;
            }
            s.frameValue = 0;
        }

        // The swapchain tracks the window; the window's OWN target follows it.
        // Target resources (depth and colour planes) are NOT made here any more:
        // CreateTargetResources makes them lazily once a swapchain image exists,
        // because their format has to come from that image.
        s.width = width;
        s.height = height;
        s.own.width = width;
        s.own.height = height;
        s.own.followWindow = true;
        OS::IO::O::log("Atmosphere", "CreateSwapChain", "Swapchain %ux%u", width, height);
        return true;
    }

    // -----------------------------------------------------------------------
    // A target's resources: its colour plane, its depth plane, and both colour
    // views. Called LAZILY from the first frame that renders into the target.
    //
    // WHY LAZY: the colour format has to be the swapchain image's own. The
    // surface picks that format (this driver picks RGBA8_UNORM, format 11) and a
    // scene pipeline built against it is rejected if it attaches anything else.
    // Taking the image's own format makes the match true by construction.
    // -----------------------------------------------------------------------
    bool C::CreateTargetResources(Target& t, const nri::Texture* image) {
        nri::TextureDesc imageDesc = core.GetTextureDesc(*image);
        nri::Format format = imageDesc.format;

        // SIZE: a window's own target follows the image (the swapchain is what
        // it must match, and the image is authoritative about that). A NAMED
        // target keeps the size it was created with, because a RenderTexture is
        // not tied to a window - a reflection probe or a post chain wants its own
        // resolution. The FORMAT always comes from the image either way.
        uint32_t width = t.followWindow ? imageDesc.width : t.width;
        uint32_t height = t.followWindow ? imageDesc.height : t.height;

        // ---- DEPTH ---------------------------------------------------------
        // D32_SFLOAT is depth-only (no stencil), which is all this needs -
        // stencil would cost a whole plane for nothing.
        nri::TextureDesc depthDesc = {};
        depthDesc.type = nri::TextureType::TEXTURE_2D;
        depthDesc.usage = nri::TextureUsageBits::DEPTH_STENCIL_ATTACHMENT;
        depthDesc.format = nri::Format::D32_SFLOAT;
        depthDesc.width = width;
        depthDesc.height = height;
        depthDesc.mipNum = 1;
        depthDesc.layerNum = 1;
        depthDesc.sampleNum = 1;

        if (core.CreateCommittedTexture(*device, nri::MemoryLocation::DEVICE, 0.0f,
                                        depthDesc, t.depthTexture) != nri::Result::SUCCESS) {
            OS::IO::O::log("Atmosphere", "CreateTargetResources", "depth texture failed");
            t.depthTexture = nullptr;
            return false;
        }

        nri::TextureViewDesc depthViewDesc = {};
        depthViewDesc.texture = t.depthTexture;
        depthViewDesc.type = nri::TextureView::DEPTH_STENCIL_ATTACHMENT;
        depthViewDesc.format = nri::Format::D32_SFLOAT;
        depthViewDesc.mipNum = 1;
        depthViewDesc.layerNum = 1;
        depthViewDesc.planes = nri::PlaneBits::DEPTH;
        if (core.CreateTextureView(depthViewDesc, t.depthView) != nri::Result::SUCCESS) {
            OS::IO::O::log("Atmosphere", "CreateTargetResources", "depth view failed");
            core.DestroyTexture(t.depthTexture);
            t.depthTexture = nullptr;
            t.depthView = nullptr;
            return false;
        }

        // ---- COLOUR --------------------------------------------------------
        // COLOR_ATTACHMENT for the scene pass, SHADER_RESOURCE for the composite.
        // Both usages are declared up front - a Vulkan image cannot gain one later.
        // HOST_TRANSFER is for the debug pixel readback (ANIMATE_PIXELS) and
        // for reading a finished frame back to export it later.
        nri::TextureDesc colourDesc = {};
        colourDesc.type = nri::TextureType::TEXTURE_2D;
        colourDesc.usage = nri::TextureUsageBits::COLOR_ATTACHMENT
                         | nri::TextureUsageBits::SHADER_RESOURCE
                         | nri::TextureUsageBits::HOST_TRANSFER;
        colourDesc.format = format;
        colourDesc.width = width;
        colourDesc.height = height;
        colourDesc.mipNum = 1;
        colourDesc.layerNum = 1;
        colourDesc.sampleNum = 1;

        if (core.CreateCommittedTexture(*device, nri::MemoryLocation::DEVICE, 0.0f,
                                        colourDesc, t.colourTexture) != nri::Result::SUCCESS) {
            OS::IO::O::log("Atmosphere", "CreateTargetResources", "colour target failed");
            core.DestroyDescriptor(t.depthView);
            core.DestroyTexture(t.depthTexture);
            t.depthView = nullptr;
            t.depthTexture = nullptr;
            t.colourTexture = nullptr;
            return false;
        }

        nri::TextureViewDesc colourViewDesc = {};
        colourViewDesc.texture = t.colourTexture;
        colourViewDesc.type = nri::TextureView::COLOR_ATTACHMENT;
        colourViewDesc.format = format;
        colourViewDesc.mipNum = 1;
        colourViewDesc.layerNum = 1;
        colourViewDesc.planes = nri::PlaneBits::COLOR;
        if (core.CreateTextureView(colourViewDesc, t.colourView) != nri::Result::SUCCESS) {
            OS::IO::O::log("Atmosphere", "CreateTargetResources", "colour view failed");
            core.DestroyTexture(t.colourTexture);
            core.DestroyDescriptor(t.depthView);
            core.DestroyTexture(t.depthTexture);
            t.colourTexture = nullptr;
            t.colourView = nullptr;
            t.depthView = nullptr;
            t.depthTexture = nullptr;
            return false;
        }

        // The SAMPLING view, a second view over the same texture: one view cannot
        // be both an attachment and a shader resource, and each pass uses its own.
        nri::TextureViewDesc sampleViewDesc = {};
        sampleViewDesc.texture = t.colourTexture;
        sampleViewDesc.type = nri::TextureView::TEXTURE;
        sampleViewDesc.format = format;
        sampleViewDesc.mipNum = 1;
        sampleViewDesc.layerNum = 1;
        sampleViewDesc.planes = nri::PlaneBits::COLOR;
        if (core.CreateTextureView(sampleViewDesc, t.colourSampleView) != nri::Result::SUCCESS) {
            OS::IO::O::log("Atmosphere", "CreateTargetResources", "colour sample view failed");
            core.DestroyDescriptor(t.colourView);
            core.DestroyTexture(t.colourTexture);
            core.DestroyDescriptor(t.depthView);
            core.DestroyTexture(t.depthTexture);
            t.colourTexture = nullptr;
            t.colourView = nullptr;
            t.colourSampleView = nullptr;
            t.depthView = nullptr;
            t.depthTexture = nullptr;
            return false;
        }

        t.width = width;
        t.height = height;

        // The composite set outlives a resize (its pool and sampler are
        // format-bound), but its texture binding still points at the OLD
        // sampling view. Re-point it at the new one now that it exists.
        if (t.compositeSet) {
            const nri::Descriptor* viewPtr = t.colourSampleView;
            nri::UpdateDescriptorRangeDesc update = {};
            update.descriptorSet = t.compositeSet;
            update.rangeIndex = 1;
            update.baseDescriptor = 0;
            update.descriptors = &viewPtr;
            update.descriptorNum = 1;
            core.UpdateDescriptorRanges(&update, 1);
        }

        OS::IO::O::log("Atmosphere", "CreateTargetResources", "Target %ux%u (format %d)",
                       (unsigned)t.width, (unsigned)t.height, (int)format);
        return true;
    }

    // -----------------------------------------------------------------------
    // Frees a target's resources. The order matters and is the reverse of
    // creation: anything that POINTS AT a thing goes before the thing.
    // -----------------------------------------------------------------------
    void C::DestroyTargetResources(Target& t) {
        // The set points at the sampling view, and the pool owns the set.
        if (t.compositePool) core.DestroyDescriptorPool(t.compositePool);
        if (t.compositeSampler) core.DestroyDescriptor(t.compositeSampler);
        t.compositePool = nullptr;
        t.compositeSampler = nullptr;
        t.compositeSet = nullptr;

        if (t.colourSampleView) core.DestroyDescriptor(t.colourSampleView);
        if (t.colourView) core.DestroyDescriptor(t.colourView);
        if (t.colourTexture) core.DestroyTexture(t.colourTexture);
        t.colourSampleView = nullptr;
        t.colourView = nullptr;
        t.colourTexture = nullptr;

        if (t.depthView) core.DestroyDescriptor(t.depthView);
        if (t.depthTexture) core.DestroyTexture(t.depthTexture);
        t.depthView = nullptr;
        t.depthTexture = nullptr;

        // A pipeline holds a reference to its layout, so the pipeline goes first.
        if (t.compositePipeline) core.DestroyPipeline(t.compositePipeline);
        if (t.compositeLayout) core.DestroyPipelineLayout(t.compositeLayout);
        t.compositePipeline = nullptr;
        t.compositeLayout = nullptr;

        if (t.trianglePipeline) core.DestroyPipeline(t.trianglePipeline);
        if (t.pipelineLayout) core.DestroyPipelineLayout(t.pipelineLayout);
        t.trianglePipeline = nullptr;
        t.pipelineLayout = nullptr;

        if (t.vectorPipeline) core.DestroyPipeline(t.vectorPipeline);
        if (t.vectorLayout) core.DestroyPipelineLayout(t.vectorLayout);
        t.vectorPipeline = nullptr;
        t.vectorLayout = nullptr;

        if (t.textPipeline) core.DestroyPipeline(t.textPipeline);
        t.textPipeline = nullptr;

        t.pipelineTried = false;
        t.vectorTried = false;
        t.textTried = false;
        t.compositeTried = false;
        t.resourcesTried = false;
    }

    // -----------------------------------------------------------------------
    // Frees ONLY the size-bound resources of a target: its colour and depth
    // planes and their views. Pipelines, layouts, the composite sampler, pool
    // and set, and the flags that track them are all FORMAT-bound and stay -
    // they are valid for any extent of the same format. This is what makes a
    // resize cheap: without it every resize step re-read the shaders from disk
    // and recompiled all four pipelines.
    //
    // The composite set's texture binding still points at the old sampling
    // view; CreateTargetResources re-points it when the new view exists.
    // -----------------------------------------------------------------------
    void C::ReleaseTargetSizeResources(Target& t) {
        if (t.colourSampleView) core.DestroyDescriptor(t.colourSampleView);
        if (t.colourView) core.DestroyDescriptor(t.colourView);
        if (t.colourTexture) core.DestroyTexture(t.colourTexture);
        t.colourSampleView = nullptr;
        t.colourView = nullptr;
        t.colourTexture = nullptr;

        if (t.depthView) core.DestroyDescriptor(t.depthView);
        if (t.depthTexture) core.DestroyTexture(t.depthTexture);
        t.depthView = nullptr;
        t.depthTexture = nullptr;

        t.resourcesTried = false;
    }

    // -----------------------------------------------------------------------
    // A named target: somewhere to render that is NOT the window.
    //
    // This is the whole point of the target abstraction. A window's own target
    // (id 0) exists so the frame is decoupled from the swapchain; a NAMED target
    // goes further and lets a pass render into a texture no window owns, which a
    // camera stack, a reflection probe or a post-FX chain needs.
    //
    // The resources are NOT made here. CreateTarget only records the size and
    // clear colour; the colour plane's FORMAT must come from a real swapchain
    // image, so the first frame that actually renders into this target makes
    // them (see the resourcesTried call in PresentWindow).
    // -----------------------------------------------------------------------
    uint64_t C::CreateTarget(uint32_t width, uint32_t height, float r, float g, float b) {
        if (!device) {
            OS::IO::O::log("Atmosphere", "CreateTarget", "no device");
            return 0;
        }
        if (width == 0 || height == 0) {
            OS::IO::O::log("Atmosphere", "CreateTarget", "zero extent %ux%u", width, height);
            return 0;
        }

        // Id 0 is reserved for the window's own target, so ids start at 1.
        uint64_t id = nextTargetId++;
        Target& t = targets[id];
        t.width = width;
        t.height = height;
        t.r = r; t.g = g; t.b = b;
        // followWindow stays false: a named target keeps the size it was given
        // and does not chase the window.
        OS::IO::O::log("Atmosphere", "CreateTarget", "Target %llu %ux%u",
                       (unsigned long long)id, width, height);
        return id;
    }

    // Frees a named target. QueueWaitIdle first: a frame may still be reading
    // its planes. An unknown id is a no-op, so a double destroy is harmless.
    void C::DestroyTarget(uint64_t targetId) {
        if (targetId == 0) return;      // id 0 is the window's own target
        auto it = targets.find(targetId);
        if (it == targets.end()) return;

        core.QueueWaitIdle(queue);
        DestroyTargetResources(it->second);
        targets.erase(it);
        OS::IO::O::log("Atmosphere", "DestroyTarget", "Target %llu destroyed",
                       (unsigned long long)targetId);
    }

    // Push a target's size and clear colour in from outside. Called once a frame
    // by whoever owns the target, because reflection writes fields directly and
    // never calls a setter - see the header comment.
    void C::ConfigureTarget(uint64_t targetId, uint32_t width, uint32_t height,
                            float r, float g, float b) {
        if (targetId == 0) return;
        auto it = targets.find(targetId);
        if (it == targets.end()) return;
        Target& t = it->second;

        // The colour is read by the clear every frame, so assigning it is enough.
        t.r = r; t.g = g; t.b = b;

        if (width == 0 || height == 0) return;      // keep what we have
        if (width == t.width && height == t.height) return;

        // A size change means the planes are the wrong extent. Free ONLY the
        // size-bound planes and clear resourcesTried so the next frame re-makes
        // them at the new size; the format-bound pipelines survive.
        // QueueWaitIdle first: a frame may still be reading them.
        core.QueueWaitIdle(queue);
        ReleaseTargetSizeResources(t);
        t.width = width;
        t.height = height;
    }

    bool C::CreateTrianglePipeline(Target& t, const nri::Texture* image) {
        // The attachment format is the swapchain image's own format, read back
        // from the device rather than assumed: a pipeline whose colour
        // attachment format does not match is rejected outright.
        nri::Format format = core.GetTextureDesc(*image).format;

        // Slang-compiled SPIR-V, read as raw bytes. Binary mode matters on
        // Windows; harmless here, and correct either way.
        std::ifstream file(ShaderRoot() + "triangle.spv",
                           std::ios::binary | std::ios::ate);
        if (!file) {
            OS::IO::O::log("Atmosphere", "CreateTrianglePipeline", "cannot open triangle.spv");
            return false;
        }
        std::streamsize size = file.tellg();
        file.seekg(0, std::ios::beg);
        std::vector<char> code((size_t)size);
        if (!file.read(code.data(), size)) {
            OS::IO::O::log("Atmosphere", "CreateTrianglePipeline", "cannot read triangle.spv");
            return false;
        }

        // An empty pipeline layout: no uniforms, no descriptors, no bindings.
        // The shader only needs SV_VertexID, which needs nothing bound.
        nri::PipelineLayoutDesc layoutDesc = {};
        layoutDesc.shaderStages = nri::StageBits::VERTEX_SHADER | nri::StageBits::FRAGMENT_SHADER;
        if (core.CreatePipelineLayout(*device, layoutDesc, t.pipelineLayout) != nri::Result::SUCCESS) {
            OS::IO::O::log("Atmosphere", "CreateTrianglePipeline", "CreatePipelineLayout failed");
            return false;
        }

        nri::ShaderDesc shaders[2] = {};
        shaders[0].stage = nri::StageBits::VERTEX_SHADER;
        shaders[0].bytecode = code.data();
        shaders[0].size = (uint64_t)code.size();
        // Slang names the entry points; NRI's default is "main", so both are
        // given explicitly or the pipeline would look for a function that is
        // not there.
        shaders[0].entryPointName = "vsMain";

        shaders[1].stage = nri::StageBits::FRAGMENT_SHADER;
        shaders[1].bytecode = code.data();
        shaders[1].size = (uint64_t)code.size();
        shaders[1].entryPointName = "fsMain";

        // No vertexInput: positions come from SV_VertexID, so no layout and no
        // buffer. A null here is what keeps this the smallest possible pipeline.
        nri::InputAssemblyDesc inputAssembly = {};
        inputAssembly.topology = nri::Topology::TRIANGLE_LIST;
        inputAssembly.primitiveRestart = nri::PrimitiveRestart::DISABLED;

        nri::RasterizationDesc rasterization = {};
        rasterization.fillMode = nri::FillMode::SOLID;
        // Nothing is culled: the triangle's winding should not be able to make
        // the very first draw invisible if it is wrong.
        //
        // MEASURED, so this is a choice and not a guess: with cullMode BACK and
        // frontCounterClockwise true the triangle still drew, identical bbox
        // (1792x935+384+217), so it does wind counter-clockwise in framebuffer
        // space and culling can be turned on later without flipping anything.
        // NONE stays for now because the first draw should be un-losable.
        rasterization.cullMode = nri::CullMode::NONE;
        rasterization.frontCounterClockwise = true;

        // One sample, no MSAA.
        nri::MultisampleDesc multisample = {};
        multisample.sampleNum = 1;
        multisample.sampleMask = nri::ALL;

        nri::ColorAttachmentDesc colour = {};
        colour.format = format;
        colour.colorWriteMask = nri::ColorWriteBits::RGBA;
        colour.blendEnabled = false;

        nri::OutputMergerDesc outputMerger = {};
        outputMerger.colors = &colour;
        outputMerger.colorNum = 1;
        // ---- DEPTH STATE ---------------------------------------------------
        // LESS keeps the fragment whose z is SMALLER, which in this engine's
        // clip space is the NEARER one, so the near triangle wins where the two
        // overlap. write = true is what actually records the depth: with it off
        // the test would read a buffer nothing ever filled.
        //
        // boundsTest is off - it needs CmdSetDepthBounds and there is no reason
        // to clip a band yet.
        outputMerger.depth = {};
        outputMerger.depth.compareOp = nri::CompareOp::LESS;
        outputMerger.depth.write = true;
        outputMerger.depth.boundsTest = false;
        // Must match the depth texture and the attachment view made in
        // CreateSwapChain. UNKNOWN here would mean "no depth at all", and the
        // pipeline would be built for a colour-only pass while the render pass
        // attaches a depth plane - rejected as a mismatch.
        outputMerger.depthStencilFormat = nri::Format::D32_SFLOAT;

        nri::GraphicsPipelineDesc desc = {};
        desc.pipelineLayout = t.pipelineLayout;
        desc.vertexInput = nullptr;
        desc.inputAssembly = inputAssembly;
        desc.rasterization = rasterization;
        desc.multisample = &multisample;
        desc.outputMerger = outputMerger;
        desc.shaders = shaders;
        desc.shaderNum = 2;

        nri::Result result = core.CreateGraphicsPipeline(*device, desc, t.trianglePipeline);
        if (result != nri::Result::SUCCESS) {
            OS::IO::O::log("Atmosphere", "CreateTrianglePipeline", "CreateGraphicsPipeline failed ('%d')", (int)result);
            core.DestroyPipelineLayout(t.pipelineLayout);
            t.pipelineLayout = nullptr;
            return false;
        }

        OS::IO::O::log("Atmosphere", "CreateTrianglePipeline", "Triangle pipeline ready (format %d)", (int)format);
        return true;
    }

    // -----------------------------------------------------------------------
    // The vector pipeline: solid-colour 2D triangles with a vertex buffer.
    //
    // First pipeline in Atmosphere with a vertex input layout and root
    // constants. Built once per target lifetime because the colour format is
    // target-bound, same one-attempt rule as the triangle.
    // -----------------------------------------------------------------------
    bool C::CreateVectorPipeline(Target& t, const nri::Texture* image) {
        nri::Format format = core.GetTextureDesc(*image).format;

        std::ifstream file(ShaderRoot() + "vector.spv",
                           std::ios::binary | std::ios::ate);
        if (!file) {
            OS::IO::O::log("Atmosphere", "CreateVectorPipeline", "cannot open vector.spv");
            return false;
        }
        std::streamsize size = file.tellg();
        file.seekg(0, std::ios::beg);
        std::vector<char> code((size_t)size);
        if (!file.read(code.data(), size)) {
            OS::IO::O::log("Atmosphere", "CreateVectorPipeline", "cannot read vector.spv");
            return false;
        }

        // One root constant block: the target size, two floats. The shader's
        // [[vk::push_constant]] block is 8 bytes at offset 0, which is what the
        // Vulkan backend maps rootConstant #0 to.
        nri::RootConstantDesc rootConstant = {};
        rootConstant.registerIndex = 0;
        rootConstant.size = sizeof(float) * 2;
        rootConstant.shaderStages = nri::StageBits::VERTEX_SHADER;

        nri::PipelineLayoutDesc layoutDesc = {};
        layoutDesc.shaderStages = nri::StageBits::VERTEX_SHADER | nri::StageBits::FRAGMENT_SHADER;
        layoutDesc.rootConstants = &rootConstant;
        layoutDesc.rootConstantNum = 1;
        if (core.CreatePipelineLayout(*device, layoutDesc, t.vectorLayout) != nri::Result::SUCCESS) {
            OS::IO::O::log("Atmosphere", "CreateVectorPipeline", "CreatePipelineLayout failed");
            return false;
        }

        nri::ShaderDesc shaders[2] = {};
        shaders[0].stage = nri::StageBits::VERTEX_SHADER;
        shaders[0].bytecode = code.data();
        shaders[0].size = (uint64_t)code.size();
        shaders[0].entryPointName = "vsMain";
        shaders[1].stage = nri::StageBits::FRAGMENT_SHADER;
        shaders[1].bytecode = code.data();
        shaders[1].size = (uint64_t)code.size();
        shaders[1].entryPointName = "fsMain";

        // Vertex layout: pos float2 at offset 0, colour float4 at offset 8.
        // Location numbers match [[vk::location(n)]] in vector.slang.
        nri::VertexAttributeDesc attributes[2] = {};
        attributes[0].d3d.semanticName = "POSITION";
        attributes[0].d3d.semanticIndex = 0;
        attributes[0].vk.location = 0;
        attributes[0].offset = 0;
        attributes[0].format = nri::Format::RG32_SFLOAT;
        attributes[0].streamIndex = 0;
        attributes[1].d3d.semanticName = "COLOR";
        attributes[1].d3d.semanticIndex = 0;
        attributes[1].vk.location = 1;
        attributes[1].offset = 8;
        attributes[1].format = nri::Format::RGBA32_SFLOAT;
        attributes[1].streamIndex = 0;

        nri::VertexStreamDesc stream = {};
        stream.bindingSlot = 0;
        stream.stepRate = nri::VertexStreamStepRate::PER_VERTEX;
        stream.stride = sizeof(VectorVertex);

        nri::VertexInputDesc vertexInput = {};
        vertexInput.attributes = attributes;
        vertexInput.attributeNum = 2;
        vertexInput.streams = &stream;
        vertexInput.streamNum = 1;

        nri::InputAssemblyDesc inputAssembly = {};
        inputAssembly.topology = nri::Topology::TRIANGLE_LIST;
        inputAssembly.primitiveRestart = nri::PrimitiveRestart::DISABLED;

        nri::RasterizationDesc rasterization = {};
        rasterization.fillMode = nri::FillMode::SOLID;
        rasterization.cullMode = nri::CullMode::NONE;

        nri::MultisampleDesc multisample = {};
        multisample.sampleNum = 1;
        multisample.sampleMask = nri::ALL;

        // Alpha blending: SRC_ALPHA / ONE_MINUS_SRC_ALPHA for colour, ONE /
        // ONE_MINUS_SRC_ALPHA for alpha. Onion skin and UI opacity need it.
        nri::ColorAttachmentDesc colour = {};
        colour.format = format;
        colour.colorWriteMask = nri::ColorWriteBits::RGBA;
        colour.blendEnabled = true;
        colour.colorBlend.srcFactor = nri::BlendFactor::SRC_ALPHA;
        colour.colorBlend.dstFactor = nri::BlendFactor::ONE_MINUS_SRC_ALPHA;
        colour.colorBlend.op = nri::BlendOp::ADD;
        colour.alphaBlend.srcFactor = nri::BlendFactor::ONE;
        colour.alphaBlend.dstFactor = nri::BlendFactor::ONE_MINUS_SRC_ALPHA;
        colour.alphaBlend.op = nri::BlendOp::ADD;

        nri::OutputMergerDesc outputMerger = {};
        outputMerger.colors = &colour;
        outputMerger.colorNum = 1;
        // No depth test: painter's order. The pass still attaches a depth
        // plane, so the format has to match it even though it is unused here.
        outputMerger.depth = {};
        outputMerger.depth.compareOp = nri::CompareOp::NONE;
        outputMerger.depth.write = false;
        outputMerger.depth.boundsTest = false;
        outputMerger.depthStencilFormat = nri::Format::D32_SFLOAT;

        nri::GraphicsPipelineDesc desc = {};
        desc.pipelineLayout = t.vectorLayout;
        desc.vertexInput = &vertexInput;
        desc.inputAssembly = inputAssembly;
        desc.rasterization = rasterization;
        desc.multisample = &multisample;
        desc.outputMerger = outputMerger;
        desc.shaders = shaders;
        desc.shaderNum = 2;

        nri::Result result = core.CreateGraphicsPipeline(*device, desc, t.vectorPipeline);
        if (result != nri::Result::SUCCESS) {
            OS::IO::O::log("Atmosphere", "CreateVectorPipeline", "CreateGraphicsPipeline failed ('%d')", (int)result);
            core.DestroyPipelineLayout(t.vectorLayout);
            t.vectorLayout = nullptr;
            return false;
        }

        OS::IO::O::log("Atmosphere", "CreateVectorPipeline", "Vector pipeline ready (format %d)", (int)format);
        return true;
    }

    // -----------------------------------------------------------------------
    // The dynamic vertex buffer the vector batch is uploaded into. HOST_UPLOAD
    // memory, mapped only for the copy - PresentWindow has already waited on
    // the frame fence, so the previous frame is done reading it.
    // -----------------------------------------------------------------------
    bool C::EnsureVectorBuffer(uint32_t vertexCount) {
        uint64_t needed = (uint64_t)vertexCount * sizeof(VectorVertex);
        if (vectorBuffer && vectorBufferCapacity >= needed) return true;

        if (vectorBuffer) {
            core.DestroyBuffer(vectorBuffer);
            vectorBuffer = nullptr;
            vectorBufferCapacity = 0;
        }

        // Start at 64 KB so a small batch does not re-make the buffer each frame.
        uint64_t capacity = needed < 65536 ? 65536 : needed * 2;
        nri::BufferDesc desc = {};
        desc.size = capacity;
        desc.structureStride = 0;
        desc.usage = nri::BufferUsageBits::VERTEX;
        desc.byteAddress = false;

        if (core.CreateCommittedBuffer(*device, nri::MemoryLocation::HOST_UPLOAD,
                                       1.0f, desc, vectorBuffer) != nri::Result::SUCCESS) {
            OS::IO::O::log("Atmosphere", "EnsureVectorBuffer", "CreateCommittedBuffer failed");
            vectorBuffer = nullptr;
            vectorBufferCapacity = 0;
            return false;
        }
        vectorBufferCapacity = capacity;
        return true;
    }

    // -----------------------------------------------------------------------
    // Global text resources: sampler, pipeline layout (descriptor set 0 =
    // sampler + texture, root constant 0 = target size) and the descriptor
    // pool that per-texture sets come from. Not target-bound, so built once.
    // -----------------------------------------------------------------------
    bool C::CreateTextResources() {
        if (textLayout) return true;

        nri::SamplerDesc samplerDesc = {};
        samplerDesc.filters.min = nri::Filter::LINEAR;
        samplerDesc.filters.mag = nri::Filter::LINEAR;
        samplerDesc.filters.mip = nri::Filter::LINEAR;
        samplerDesc.filters.op = nri::FilterOp::AVERAGE;
        samplerDesc.addressModes.u = nri::AddressMode::CLAMP_TO_EDGE;
        samplerDesc.addressModes.v = nri::AddressMode::CLAMP_TO_EDGE;
        samplerDesc.addressModes.w = nri::AddressMode::CLAMP_TO_EDGE;
        samplerDesc.mipMin = 0.0f;
        samplerDesc.mipMax = 1.0f;
        if (core.CreateSampler(*device, samplerDesc, textSampler) != nri::Result::SUCCESS) {
            OS::IO::O::log("Atmosphere", "CreateTextResources", "CreateSampler failed");
            textSampler = nullptr;
            return false;
        }

        nri::DescriptorRangeDesc ranges[2] = {};
        ranges[0].baseRegisterIndex = 0;
        ranges[0].descriptorNum = 1;
        ranges[0].descriptorType = nri::DescriptorType::SAMPLER;
        ranges[0].shaderStages = nri::StageBits::FRAGMENT_SHADER;
        ranges[1].baseRegisterIndex = 0;
        ranges[1].descriptorNum = 1;
        ranges[1].descriptorType = nri::DescriptorType::TEXTURE;
        ranges[1].shaderStages = nri::StageBits::FRAGMENT_SHADER;

        nri::DescriptorSetDesc setDesc = {};
        setDesc.registerSpace = 0;
        setDesc.ranges = ranges;
        setDesc.rangeNum = 2;

        nri::RootConstantDesc rootConstant = {};
        rootConstant.registerIndex = 0;
        rootConstant.size = sizeof(float) * 2;
        rootConstant.shaderStages = nri::StageBits::VERTEX_SHADER;

        nri::PipelineLayoutDesc layoutDesc = {};
        layoutDesc.rootRegisterSpace = 0;
        layoutDesc.rootConstants = &rootConstant;
        layoutDesc.rootConstantNum = 1;
        layoutDesc.descriptorSets = &setDesc;
        layoutDesc.descriptorSetNum = 1;
        layoutDesc.shaderStages = nri::StageBits::VERTEX_SHADER | nri::StageBits::FRAGMENT_SHADER;
        if (core.CreatePipelineLayout(*device, layoutDesc, textLayout) != nri::Result::SUCCESS) {
            OS::IO::O::log("Atmosphere", "CreateTextResources", "CreatePipelineLayout failed");
            core.DestroyDescriptor(textSampler);
            textSampler = nullptr;
            textLayout = nullptr;
            return false;
        }

        nri::DescriptorPoolDesc poolDesc = {};
        poolDesc.descriptorSetMaxNum = 32;
        // One sampler per texture set (each set binds its own sampler+texture),
        // so the sampler budget must match the set/texture budget.
        poolDesc.samplerMaxNum = 32;
        poolDesc.textureMaxNum = 32;
        if (core.CreateDescriptorPool(*device, poolDesc, texturePool) != nri::Result::SUCCESS) {
            OS::IO::O::log("Atmosphere", "CreateTextResources", "CreateDescriptorPool failed");
            core.DestroyPipelineLayout(textLayout);
            core.DestroyDescriptor(textSampler);
            textLayout = nullptr;
            textSampler = nullptr;
            texturePool = nullptr;
            return false;
        }

        return true;
    }

    // -----------------------------------------------------------------------
    // Upload host RGBA8 pixels into a texture. Three steps because the
    // synchronous host copy needs the image in GENERAL / HOST_WRITE, and the
    // shader needs it in SHADER_RESOURCE afterwards:
    //   barrier UNDEFINED -> GENERAL, host copy, barrier GENERAL -> SHADER_RESOURCE.
    // -----------------------------------------------------------------------
    bool C::UploadTexture(TextureResource& r, uint32_t width, uint32_t height,
                          const uint8_t* rgbaPixels) {
        nri::CommandAllocator* alloc = nullptr;
        nri::CommandBuffer* cmd = nullptr;
        if (core.CreateCommandAllocator(*queue, alloc) != nri::Result::SUCCESS) {
            OS::IO::O::log("Atmosphere", "UploadTexture", "CreateCommandAllocator failed");
            return false;
        }
        if (core.CreateCommandBuffer(*alloc, cmd) != nri::Result::SUCCESS) {
            OS::IO::O::log("Atmosphere", "UploadTexture", "CreateCommandBuffer failed");
            core.DestroyCommandAllocator(alloc);
            return false;
        }

        auto recordBarrier = [&](nri::AccessBits beforeAccess, nri::Layout beforeLayout,
                                 nri::StageBits beforeStages, nri::AccessBits afterAccess,
                                 nri::Layout afterLayout, nri::StageBits afterStages) -> bool {
            core.ResetCommandAllocator(*alloc);
            if (core.BeginCommandBuffer(*cmd, nullptr) != nri::Result::SUCCESS) return false;

            nri::TextureBarrierDesc barrier = {};
            barrier.texture = r.texture;
            barrier.before.access = beforeAccess;
            barrier.before.layout = beforeLayout;
            barrier.before.stages = beforeStages;
            barrier.after.access = afterAccess;
            barrier.after.layout = afterLayout;
            barrier.after.stages = afterStages;
            barrier.mipNum = 1;
            barrier.layerNum = 1;
            barrier.planes = nri::PlaneBits::COLOR;

            nri::BarrierDesc barriers = {};
            barriers.textures = &barrier;
            barriers.textureNum = 1;
            core.CmdBarrier(*cmd, barriers);

            if (core.EndCommandBuffer(*cmd) != nri::Result::SUCCESS) return false;

            const nri::CommandBuffer* cmds[1] = { cmd };
            nri::QueueSubmitDesc submit = {};
            submit.commandBuffers = cmds;
            submit.commandBufferNum = 1;
            if (core.QueueSubmit(*queue, submit) != nri::Result::SUCCESS) return false;
            core.QueueWaitIdle(queue);
            return true;
        };

        bool ok = recordBarrier(nri::AccessBits::NONE, nri::Layout::UNDEFINED, nri::StageBits::NONE,
                                nri::AccessBits::HOST_WRITE, nri::Layout::GENERAL, nri::StageBits::HOST);
        if (ok) {
            nri::UploadHostMemoryToTextureDesc upload = {};
            upload.srcData = rgbaPixels;
            upload.dstTexture = r.texture;
            upload.dstRegion.x = 0;
            upload.dstRegion.y = 0;
            upload.dstRegion.z = 0;
            upload.dstRegion.width = width;
            upload.dstRegion.height = height;
            upload.dstRegion.depth = 1;
            upload.dstRegion.mipOffset = 0;
            upload.dstRegion.layerOffset = 0;
            upload.dstRegion.planes = nri::PlaneBits::COLOR;
            upload.srcRowPitch = width * 4;
            ok = core.UploadHostMemoryToTexture(*queue, &upload, 1) == nri::Result::SUCCESS;
            if (!ok) OS::IO::O::log("Atmosphere", "UploadTexture", "UploadHostMemoryToTexture failed");
        }
        if (ok) {
            ok = recordBarrier(nri::AccessBits::HOST_WRITE, nri::Layout::GENERAL, nri::StageBits::HOST,
                               nri::AccessBits::SHADER_RESOURCE, nri::Layout::SHADER_RESOURCE,
                               nri::StageBits::FRAGMENT_SHADER);
        }

        core.DestroyCommandBuffer(cmd);
        core.DestroyCommandAllocator(alloc);
        return ok;
    }

    uint64_t C::CreateTexture(uint32_t width, uint32_t height, const uint8_t* rgbaPixels) {
        if (!device || !rgbaPixels || width == 0 || height == 0) return 0;
        if (!textLayout && !CreateTextResources()) return 0;

        TextureResource r = {};
        r.width = width;
        r.height = height;

        nri::TextureDesc desc = {};
        desc.type = nri::TextureType::TEXTURE_2D;
        desc.usage = nri::TextureUsageBits::SHADER_RESOURCE | nri::TextureUsageBits::HOST_TRANSFER;
        desc.format = nri::Format::RGBA8_UNORM;
        desc.width = width;
        desc.height = height;
        desc.mipNum = 1;
        desc.layerNum = 1;
        desc.sampleNum = 1;
        if (core.CreateCommittedTexture(*device, nri::MemoryLocation::DEVICE, 0.0f,
                                        desc, r.texture) != nri::Result::SUCCESS) {
            OS::IO::O::log("Atmosphere", "CreateTexture", "CreateCommittedTexture failed");
            return 0;
        }

        nri::TextureViewDesc viewDesc = {};
        viewDesc.texture = r.texture;
        viewDesc.type = nri::TextureView::TEXTURE;
        viewDesc.format = nri::Format::RGBA8_UNORM;
        viewDesc.mipNum = 1;
        viewDesc.layerNum = 1;
        viewDesc.planes = nri::PlaneBits::COLOR;
        if (core.CreateTextureView(viewDesc, r.view) != nri::Result::SUCCESS) {
            OS::IO::O::log("Atmosphere", "CreateTexture", "CreateTextureView failed");
            core.DestroyTexture(r.texture);
            return 0;
        }

        if (!UploadTexture(r, width, height, rgbaPixels)) {
            core.DestroyDescriptor(r.view);
            core.DestroyTexture(r.texture);
            return 0;
        }

        if (core.AllocateDescriptorSets(*texturePool, *textLayout, 0, &r.set, 1, 0) != nri::Result::SUCCESS) {
            OS::IO::O::log("Atmosphere", "CreateTexture", "AllocateDescriptorSets failed");
            core.DestroyDescriptor(r.view);
            core.DestroyTexture(r.texture);
            return 0;
        }

        const nri::Descriptor* samplerPtr = textSampler;
        nri::UpdateDescriptorRangeDesc update[2] = {};
        update[0].descriptorSet = r.set;
        update[0].rangeIndex = 0;
        update[0].baseDescriptor = 0;
        update[0].descriptors = &samplerPtr;
        update[0].descriptorNum = 1;

        const nri::Descriptor* viewPtr = r.view;
        update[1].descriptorSet = r.set;
        update[1].rangeIndex = 1;
        update[1].baseDescriptor = 0;
        update[1].descriptors = &viewPtr;
        update[1].descriptorNum = 1;
        core.UpdateDescriptorRanges(update, 2);

        uint64_t id = nextTextureId++;
        textureResources[id] = r;
        OS::IO::O::log("Atmosphere", "CreateTexture", "Texture %llu %ux%u",
                       (unsigned long long)id, width, height);
        return id;
    }

    void C::DestroyTexture(uint64_t textureId) {
        auto it = textureResources.find(textureId);
        if (it == textureResources.end()) return;
        TextureResource& r = it->second;
        // The descriptor set lives in the pool (not individually destroyed);
        // the view and texture do.
        if (r.view) core.DestroyDescriptor(r.view);
        if (r.texture) core.DestroyTexture(r.texture);
        textureResources.erase(it);
        if (textTextureId == textureId) textTextureId = 0;
    }

    // -----------------------------------------------------------------------
    // The text pipeline: textured alpha-blended quads. Uses the global text
    // layout; only the pipeline is built per target (the colour format binds it).
    // -----------------------------------------------------------------------
    bool C::CreateTextPipeline(Target& t, const nri::Texture* image) {
        if (!textLayout && !CreateTextResources()) return false;

        nri::Format format = core.GetTextureDesc(*image).format;

        std::ifstream file(ShaderRoot() + "text.spv",
                           std::ios::binary | std::ios::ate);
        if (!file) {
            OS::IO::O::log("Atmosphere", "CreateTextPipeline", "cannot open text.spv");
            return false;
        }
        std::streamsize size = file.tellg();
        file.seekg(0, std::ios::beg);
        std::vector<char> code((size_t)size);
        if (!file.read(code.data(), size)) {
            OS::IO::O::log("Atmosphere", "CreateTextPipeline", "cannot read text.spv");
            return false;
        }

        nri::ShaderDesc shaders[2] = {};
        shaders[0].stage = nri::StageBits::VERTEX_SHADER;
        shaders[0].bytecode = code.data();
        shaders[0].size = (uint64_t)code.size();
        shaders[0].entryPointName = "vsMain";
        shaders[1].stage = nri::StageBits::FRAGMENT_SHADER;
        shaders[1].bytecode = code.data();
        shaders[1].size = (uint64_t)code.size();
        shaders[1].entryPointName = "fsMain";

        // Vertex layout: pos float2 @0, uv float2 @8, colour float4 @16.
        nri::VertexAttributeDesc attributes[3] = {};
        attributes[0].d3d.semanticName = "POSITION";
        attributes[0].d3d.semanticIndex = 0;
        attributes[0].vk.location = 0;
        attributes[0].offset = 0;
        attributes[0].format = nri::Format::RG32_SFLOAT;
        attributes[0].streamIndex = 0;
        attributes[1].d3d.semanticName = "TEXCOORD";
        attributes[1].d3d.semanticIndex = 0;
        attributes[1].vk.location = 1;
        attributes[1].offset = 8;
        attributes[1].format = nri::Format::RG32_SFLOAT;
        attributes[1].streamIndex = 0;
        attributes[2].d3d.semanticName = "COLOR";
        attributes[2].d3d.semanticIndex = 0;
        attributes[2].vk.location = 2;
        attributes[2].offset = 16;
        attributes[2].format = nri::Format::RGBA32_SFLOAT;
        attributes[2].streamIndex = 0;

        nri::VertexStreamDesc stream = {};
        stream.bindingSlot = 0;
        stream.stepRate = nri::VertexStreamStepRate::PER_VERTEX;
        stream.stride = sizeof(TextVertex);

        nri::VertexInputDesc vertexInput = {};
        vertexInput.attributes = attributes;
        vertexInput.attributeNum = 3;
        vertexInput.streams = &stream;
        vertexInput.streamNum = 1;

        nri::InputAssemblyDesc inputAssembly = {};
        inputAssembly.topology = nri::Topology::TRIANGLE_LIST;
        inputAssembly.primitiveRestart = nri::PrimitiveRestart::DISABLED;

        nri::RasterizationDesc rasterization = {};
        rasterization.fillMode = nri::FillMode::SOLID;
        rasterization.cullMode = nri::CullMode::NONE;

        nri::MultisampleDesc multisample = {};
        multisample.sampleNum = 1;
        multisample.sampleMask = nri::ALL;

        nri::ColorAttachmentDesc colour = {};
        colour.format = format;
        colour.colorWriteMask = nri::ColorWriteBits::RGBA;
        colour.blendEnabled = true;
        colour.colorBlend.srcFactor = nri::BlendFactor::SRC_ALPHA;
        colour.colorBlend.dstFactor = nri::BlendFactor::ONE_MINUS_SRC_ALPHA;
        colour.colorBlend.op = nri::BlendOp::ADD;
        colour.alphaBlend.srcFactor = nri::BlendFactor::ONE;
        colour.alphaBlend.dstFactor = nri::BlendFactor::ONE_MINUS_SRC_ALPHA;
        colour.alphaBlend.op = nri::BlendOp::ADD;

        nri::OutputMergerDesc outputMerger = {};
        outputMerger.colors = &colour;
        outputMerger.colorNum = 1;
        outputMerger.depth = {};
        outputMerger.depth.compareOp = nri::CompareOp::NONE;
        outputMerger.depth.write = false;
        outputMerger.depth.boundsTest = false;
        outputMerger.depthStencilFormat = nri::Format::D32_SFLOAT;

        nri::GraphicsPipelineDesc desc = {};
        desc.pipelineLayout = textLayout;
        desc.vertexInput = &vertexInput;
        desc.inputAssembly = inputAssembly;
        desc.rasterization = rasterization;
        desc.multisample = &multisample;
        desc.outputMerger = outputMerger;
        desc.shaders = shaders;
        desc.shaderNum = 2;

        nri::Result result = core.CreateGraphicsPipeline(*device, desc, t.textPipeline);
        if (result != nri::Result::SUCCESS) {
            OS::IO::O::log("Atmosphere", "CreateTextPipeline", "CreateGraphicsPipeline failed ('%d')", (int)result);
            return false;
        }

        OS::IO::O::log("Atmosphere", "CreateTextPipeline", "Text pipeline ready (format %d)", (int)format);
        return true;
    }

    bool C::EnsureTextVertexBuffer(uint32_t vertexCount) {
        uint64_t needed = (uint64_t)vertexCount * sizeof(TextVertex);
        if (textVertexBuffer && textVertexBufferCapacity >= needed) return true;

        if (textVertexBuffer) {
            core.DestroyBuffer(textVertexBuffer);
            textVertexBuffer = nullptr;
            textVertexBufferCapacity = 0;
        }

        uint64_t capacity = needed < 65536 ? 65536 : needed * 2;
        nri::BufferDesc desc = {};
        desc.size = capacity;
        desc.structureStride = 0;
        desc.usage = nri::BufferUsageBits::VERTEX;
        desc.byteAddress = false;

        if (core.CreateCommittedBuffer(*device, nri::MemoryLocation::HOST_UPLOAD,
                                       1.0f, desc, textVertexBuffer) != nri::Result::SUCCESS) {
            OS::IO::O::log("Atmosphere", "EnsureTextVertexBuffer", "CreateCommittedBuffer failed");
            textVertexBuffer = nullptr;
            textVertexBufferCapacity = 0;
            return false;
        }
        textVertexBufferCapacity = capacity;
        return true;
    }

    // -----------------------------------------------------------------------
    // The composite pass's resources: a sampler, a descriptor set pointing at
    // the colour target, and the pipeline that draws the full-screen triangle.
    //
    // ONE ATTEMPT PER TARGET LIFETIME. Called from the first frame that gets far
    // enough to know the image format; a rebuild destroys and re-makes all of it
    // together with the target.
    //
    // THE SET IS REBUILT, NOT UPDATED: its single descriptor points at
    // colourSampleView, and that view is re-created whenever the target is - so
    // a set that outlived its view would point at freed memory.
    // -----------------------------------------------------------------------
    bool C::CreateCompositeResources(Target& t, const nri::Texture* image) {
        // The output format is the swapchain image's, read back rather than
        // assumed: a pipeline whose colour attachment format differs is rejected.
        nri::Format format = core.GetTextureDesc(*image).format;
        nri::TextureDesc imageDesc = core.GetTextureDesc(*image);

        // ---- SAMPLER --------------------------------------------------------
        // LINEAR and CLAMP_TO_EDGE. Nearest would be fine for a 1:1 copy, but
        // linear is what a post pass wants the moment it samples off-centre, and
        // clamp stops the edge pixels wrapping round.
        nri::SamplerDesc samplerDesc = {};
        samplerDesc.filters.min = nri::Filter::LINEAR;
        samplerDesc.filters.mag = nri::Filter::LINEAR;
        samplerDesc.filters.mip = nri::Filter::LINEAR;
        samplerDesc.filters.op = nri::FilterOp::AVERAGE;
        samplerDesc.addressModes.u = nri::AddressMode::CLAMP_TO_EDGE;
        samplerDesc.addressModes.v = nri::AddressMode::CLAMP_TO_EDGE;
        samplerDesc.addressModes.w = nri::AddressMode::CLAMP_TO_EDGE;
        samplerDesc.mipMin = 0.0f;
        samplerDesc.mipMax = 1.0f;
        if (core.CreateSampler(*device, samplerDesc, t.compositeSampler) != nri::Result::SUCCESS) {
            OS::IO::O::log("Atmosphere", "CreateCompositeResources", "CreateSampler failed");
            return false;
        }

        // ---- PIPELINE LAYOUT ------------------------------------------------
        // ONE set, registerSpace 0, two ranges. The base registers are 0 for both
        // because the two live in different heaps: a SAMPLER gets the device's
        // sRegister offset (0) and a TEXTURE the tRegister offset (1), so this
        // resolves to bindings 0 and 1 - exactly what composite.slang declares.
        nri::DescriptorRangeDesc ranges[2] = {};
        ranges[0].baseRegisterIndex = 0;
        ranges[0].descriptorNum = 1;
        ranges[0].descriptorType = nri::DescriptorType::SAMPLER;
        ranges[0].shaderStages = nri::StageBits::FRAGMENT_SHADER;
        ranges[0].flags = nri::DescriptorRangeBits::NONE;

        ranges[1].baseRegisterIndex = 0;
        ranges[1].descriptorNum = 1;
        ranges[1].descriptorType = nri::DescriptorType::TEXTURE;
        ranges[1].shaderStages = nri::StageBits::FRAGMENT_SHADER;
        ranges[1].flags = nri::DescriptorRangeBits::NONE;

        nri::DescriptorSetDesc setDesc = {};
        setDesc.registerSpace = 0;
        setDesc.ranges = ranges;
        setDesc.rangeNum = 2;

        nri::PipelineLayoutDesc layoutDesc = {};
        layoutDesc.rootRegisterSpace = 0;
        layoutDesc.descriptorSets = &setDesc;
        layoutDesc.descriptorSetNum = 1;
        layoutDesc.shaderStages = nri::StageBits::VERTEX_SHADER | nri::StageBits::FRAGMENT_SHADER;
        if (core.CreatePipelineLayout(*device, layoutDesc, t.compositeLayout) != nri::Result::SUCCESS) {
            OS::IO::O::log("Atmosphere", "CreateCompositeResources", "CreatePipelineLayout failed");
            core.DestroyDescriptor(t.compositeSampler);
            t.compositeSampler = nullptr;
            return false;
        }

        // ---- DESCRIPTOR POOL AND SET ----------------------------------------
        // One set, one sampler, one texture. Sized for exactly what is used - a
        // bigger pool costs nothing here but says less.
        nri::DescriptorPoolDesc poolDesc = {};
        poolDesc.descriptorSetMaxNum = 1;
        poolDesc.samplerMaxNum = 1;
        poolDesc.textureMaxNum = 1;
        if (core.CreateDescriptorPool(*device, poolDesc, t.compositePool) != nri::Result::SUCCESS) {
            OS::IO::O::log("Atmosphere", "CreateCompositeResources", "CreateDescriptorPool failed");
            core.DestroyPipelineLayout(t.compositeLayout);
            core.DestroyDescriptor(t.compositeSampler);
            t.compositeLayout = nullptr;
            t.compositeSampler = nullptr;
            return false;
        }

        if (core.AllocateDescriptorSets(*t.compositePool, *t.compositeLayout, 0,
                                        &t.compositeSet, 1, 0) != nri::Result::SUCCESS) {
            OS::IO::O::log("Atmosphere", "CreateCompositeResources", "AllocateDescriptorSets failed");
            core.DestroyDescriptorPool(t.compositePool);
            core.DestroyPipelineLayout(t.compositeLayout);
            core.DestroyDescriptor(t.compositeSampler);
            t.compositePool = nullptr;
            t.compositeLayout = nullptr;
            t.compositeSampler = nullptr;
            t.compositeSet = nullptr;
            return false;
        }

        // Point the set's two descriptors at the sampler and the sampling view.
        const nri::Descriptor* samplerPtr = t.compositeSampler;
        nri::UpdateDescriptorRangeDesc update[2] = {};
        update[0].descriptorSet = t.compositeSet;
        update[0].rangeIndex = 0;
        update[0].baseDescriptor = 0;
        update[0].descriptors = &samplerPtr;
        update[0].descriptorNum = 1;

        const nri::Descriptor* viewPtr = t.colourSampleView;
        update[1].descriptorSet = t.compositeSet;
        update[1].rangeIndex = 1;
        update[1].baseDescriptor = 0;
        update[1].descriptors = &viewPtr;
        update[1].descriptorNum = 1;
        core.UpdateDescriptorRanges(update, 2);

        // ---- THE PIPELINE ---------------------------------------------------
        std::ifstream file(ShaderRoot() + "composite.spv",
                           std::ios::binary | std::ios::ate);
        if (!file) {
            OS::IO::O::log("Atmosphere", "CreateCompositeResources", "cannot open composite.spv");
            return false;
        }
        std::streamsize size = file.tellg();
        file.seekg(0, std::ios::beg);
        std::vector<char> code((size_t)size);
        if (!file.read(code.data(), size)) {
            OS::IO::O::log("Atmosphere", "CreateCompositeResources", "cannot read composite.spv");
            return false;
        }

        nri::ShaderDesc shaders[2] = {};
        shaders[0].stage = nri::StageBits::VERTEX_SHADER;
        shaders[0].bytecode = code.data();
        shaders[0].size = (uint64_t)code.size();
        shaders[0].entryPointName = "vsMain";
        shaders[1].stage = nri::StageBits::FRAGMENT_SHADER;
        shaders[1].bytecode = code.data();
        shaders[1].size = (uint64_t)code.size();
        shaders[1].entryPointName = "fsMain";

        nri::InputAssemblyDesc inputAssembly = {};
        inputAssembly.topology = nri::Topology::TRIANGLE_LIST;
        inputAssembly.primitiveRestart = nri::PrimitiveRestart::DISABLED;

        nri::RasterizationDesc rasterization = {};
        rasterization.fillMode = nri::FillMode::SOLID;
        // Culling OFF: the overshoot triangle's winding should not be able to
        // hide the whole screen the first time it runs.
        rasterization.cullMode = nri::CullMode::NONE;
        rasterization.frontCounterClockwise = true;

        nri::MultisampleDesc multisample = {};
        multisample.sampleNum = 1;
        multisample.sampleMask = nri::ALL;

        nri::ColorAttachmentDesc colour = {};
        colour.format = format;
        colour.colorWriteMask = nri::ColorWriteBits::RGBA;
        colour.blendEnabled = false;

        nri::OutputMergerDesc outputMerger = {};
        outputMerger.colors = &colour;
        outputMerger.colorNum = 1;
        // NO depth: the composite is a flat full-screen triangle at z 0, and a
        // depth test would need a depth attachment the swapchain image has not
        // got.
        outputMerger.depthStencilFormat = nri::Format::UNKNOWN;

        nri::GraphicsPipelineDesc desc = {};
        desc.pipelineLayout = t.compositeLayout;
        desc.vertexInput = nullptr;
        desc.inputAssembly = inputAssembly;
        desc.rasterization = rasterization;
        desc.multisample = &multisample;
        desc.outputMerger = outputMerger;
        desc.shaders = shaders;
        desc.shaderNum = 2;

        if (core.CreateGraphicsPipeline(*device, desc, t.compositePipeline) != nri::Result::SUCCESS) {
            OS::IO::O::log("Atmosphere", "CreateCompositeResources", "CreateGraphicsPipeline failed");
            return false;
        }

        OS::IO::O::log("Atmosphere", "CreateCompositeResources", "Composite pipeline ready (format %d)", (int)format);
        return true;
    }

    // -----------------------------------------------------------------------
    // The composite pass itself: sample the colour target onto the image.
    //
    // BETWEEN THE TWO PASSES sits the barrier that makes the target readable. It
    // is here rather than in PresentWindow because it belongs to this transition
    // and nowhere else: attachment -> shader resource, once, per frame.
    // -----------------------------------------------------------------------
    void C::RecordComposite(Surface& s, Target& t, uint32_t textureIndex, const nri::Texture* image) {
        if (!t.compositePipeline || !t.compositeSet) return;

        // ---- BARRIER --------------------------------------------------------
        // The scene wrote this texture as a COLOUR ATTACHMENT; the composite
        // reads it as a SHADER RESOURCE. Without this the read can race the
        // write and the driver may return stale or undefined contents.
        //
        // planes = COLOR because only the colour plane is being moved - the
        // depth plane stays an attachment and is not read here.
        nri::TextureBarrierDesc barrier = {};
        barrier.texture = t.colourTexture;
        barrier.before.access = nri::AccessBits::COLOR_ATTACHMENT_WRITE;
        barrier.before.layout = nri::Layout::COLOR_ATTACHMENT;
        barrier.before.stages = nri::StageBits::COLOR_ATTACHMENT;
        barrier.after.access = nri::AccessBits::SHADER_RESOURCE;
        barrier.after.layout = nri::Layout::SHADER_RESOURCE;
        barrier.after.stages = nri::StageBits::FRAGMENT_SHADER;
        barrier.mipNum = 1;
        barrier.layerNum = 1;
        barrier.planes = nri::PlaneBits::COLOR;

        nri::BarrierDesc barriers = {};
        barriers.textures = &barrier;
        barriers.textureNum = 1;
        core.CmdBarrier(*s.commandBuffer, barriers);

        // ---- THE PASS -------------------------------------------------------
        // CLEAR, because the scene pass never touched this image: the image is
        // the swapchain's, and it is fully overwritten by the triangle anyway, so
        // the clear is only a guard against a partial cover.
        nri::AttachmentDesc colour = {};
        colour.descriptor = s.imageViews[textureIndex];
        colour.loadOp = nri::LoadOp::CLEAR;
        colour.storeOp = nri::StoreOp::STORE;
        colour.clearValue.color.f = { t.r, t.g, t.b, 1.0f };

        nri::RenderingDesc rendering = {};
        rendering.colors = &colour;
        rendering.colorNum = 1;
        core.CmdBeginRendering(*s.commandBuffer, rendering);

        core.CmdSetPipeline(*s.commandBuffer, *t.compositePipeline);

        // NRI requires the layout to be set before any set is bound - without it
        // validation rejects the bind outright ("'SetPipelineLayout' has not been
        // called"), and the set has no register space to land in.
        core.CmdSetPipelineLayout(*s.commandBuffer, nri::BindPoint::GRAPHICS, *t.compositeLayout);

        // The set goes on the pipeline's ONE set index, at the graphics bind
        // point. The set's own layout says which range is which.
        nri::SetDescriptorSetDesc setBind = {};
        setBind.setIndex = 0;
        setBind.descriptorSet = t.compositeSet;
        setBind.bindPoint = nri::BindPoint::GRAPHICS;
        core.CmdSetDescriptorSet(*s.commandBuffer, setBind);

        // The viewport covers the whole image, same source of truth as the scene
        // pass - the image, not s.width.
        nri::TextureDesc imageDesc = core.GetTextureDesc(*image);
        nri::Viewport viewport = {};
        viewport.width = (float)imageDesc.width;
        viewport.height = (float)imageDesc.height;
        viewport.depthMin = 0.0f;
        viewport.depthMax = 1.0f;
        viewport.originBottomLeft = false;
        core.CmdSetViewports(*s.commandBuffer, &viewport, 1);

        nri::Rect scissor = {};
        scissor.width = imageDesc.width;
        scissor.height = imageDesc.height;
        core.CmdSetScissors(*s.commandBuffer, &scissor, 1);

        // Three vertices: the overshoot triangle. The vertex shader builds it.
        nri::DrawDesc draw = {};
        draw.vertexNum = 3;
        draw.instanceNum = 1;
        core.CmdDraw(*s.commandBuffer, draw);

        core.CmdEndRendering(*s.commandBuffer);
    }

    bool C::AttachWindow(void* window, void* display, void* surface,
                         uint64_t x11Window, int kind, uint32_t width, uint32_t height,
                         float r, float g, float b) {
        if (!device || !window) return false;
        if (kind == 0 && (!display || !surface)) {
            OS::IO::O::log("Atmosphere", "AttachWindow", "wayland needs display AND surface");
            return false;
        }
        if (kind == 1 && (!display || !x11Window)) {
            OS::IO::O::log("Atmosphere", "AttachWindow", "xlib needs display AND window");
            return false;
        }

        Surface& s = surfaces[window];
        // Record the clear colour on the window's OWN target and the native
        // handle BEFORE CreateSwapChain, so a failed create leaves nothing
        // half-set and a later rebuild has what it needs.
        s.own.r = r; s.own.g = g; s.own.b = b;
        s.nativeDisplay = display;
        s.nativeSurface = surface;
        s.nativeWindow = x11Window;
        s.nativeKind = kind;
        if (!CreateSwapChain(s, display, surface, x11Window, kind, width, height)) {
            surfaces.erase(window);
            return false;
        }
        return true;
    }

    void C::DetachWindow(void* window) {
        auto it = surfaces.find(window);
        if (it == surfaces.end()) return;
        Surface& s = it->second;

        // Drain the GPU before freeing anything: a frame may still be in
        // flight, and destroying a command buffer the GPU is reading is a
        // use-after-free the driver may only notice later.
        core.QueueWaitIdle(queue);

        // Views first - they point at swapchain images, so they must go before
        // the swapchain that owns those images.
        for (nri::Descriptor*& view : s.imageViews) {
            if (view) core.DestroyDescriptor(view);
            view = nullptr;
        }

        // The window's own target, then every named target. DestroyTargetResources
        // owns the whole ordering (views before textures, pipeline before layout).
        DestroyTargetResources(s.own);
        for (auto& pair : targets) DestroyTargetResources(pair.second);
        targets.clear();

        // Recording objects next, in reverse of how they were made: the buffer
        // was made from the allocator, so it is destroyed first.
        if (s.commandBuffer) core.DestroyCommandBuffer(s.commandBuffer);
        if (s.commandAllocator) core.DestroyCommandAllocator(s.commandAllocator);
        if (s.frameFence) core.DestroyFence(s.frameFence);

        // Swapchain before its semaphores: the semaphores are what it signals.
        if (s.swapChain) swapChainApi.DestroySwapChain(s.swapChain);
        if (s.acquireSemaphore) core.DestroyFence(s.acquireSemaphore);
        if (s.releaseSemaphore) core.DestroyFence(s.releaseSemaphore);
        surfaces.erase(it);
    }

    // -----------------------------------------------------------------------
    // Rebuild a stale swapchain, in place.
    //
    // WHY THIS EXISTS: OUT_OF_DATE is not a one-off hiccup to skip a frame over.
    // Once the window manager applies a size change, the surface stays
    // incompatible and EVERY acquire returns OUT_OF_DATE - so a caller that just
    // returns false gets a permanently black window with no error anywhere.
    // Measured: present -2 on frame 2, then acquire -2 on every frame after,
    // forever.
    //
    // The swapchain, its views and its semaphores are all bound to the old size,
    // so they go first; the command buffer and the pipeline survive, because
    // neither is size-bound. The new size comes from SDL, not from s.width,
    // because s.width is what we ASKED for and the surface is what we got.
    // -----------------------------------------------------------------------
    bool C::RebuildSwapChain(Surface& s, void* window) {
        auto rebuildStart = std::chrono::steady_clock::now();
        // Nothing may be in flight while the images are freed.
        core.QueueWaitIdle(queue);

        for (nri::Descriptor*& view : s.imageViews) {
            if (view) core.DestroyDescriptor(view);
            view = nullptr;
        }

        // Every target's planes are size-bound (the own target follows the
        // window, a named target is re-made at its own size on first use), so
        // their planes go with the swapchain. Only the SIZE-bound resources are
        // released: pipelines, layouts, sampler, pool and set are format-bound
        // and survive, so a resize does not recompile every pipeline.
        ReleaseTargetSizeResources(s.own);
        for (auto& pair : targets) ReleaseTargetSizeResources(pair.second);

        if (s.swapChain) swapChainApi.DestroySwapChain(s.swapChain);
        if (s.acquireSemaphore) core.DestroyFence(s.acquireSemaphore);
        if (s.releaseSemaphore) core.DestroyFence(s.releaseSemaphore);
        s.swapChain = nullptr;
        s.acquireSemaphore = s.releaseSemaphore = nullptr;

        // PIXELS, not logical size: a swapchain is measured in pixels, and on a
        // scaled display the two differ. PresentWindow compares against
        // SDL_GetWindowSizeInPixels, so the rebuild must use the same measure
        // or the two disagree and rebuild every frame.
        int width = 0, height = 0;
        SDL_GetWindowSizeInPixels((SDL_Window*)window, &width, &height);
        if (width <= 0 || height <= 0) {
            // Minimised: zero extent cannot make a swapchain. Try again next
            // frame - the surface is still out of date, so nothing is lost.
            return false;
        }

        if (!CreateSwapChain(s, s.nativeDisplay, s.nativeSurface,
                             s.nativeWindow, s.nativeKind,
                             (uint32_t)width, (uint32_t)height)) {
            OS::IO::O::log("Atmosphere", "RebuildSwapChain", "rebuild failed at %dx%d", width, height);
            return false;
        }

        long long rebuildMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - rebuildStart).count();
        OS::IO::O::log("Atmosphere", "RebuildSwapChain", "Rebuilt at %dx%d in %lld ms",
                       width, height, rebuildMs);
        return true;
    }

    // -----------------------------------------------------------------------
    // One frame. This is where Vulkan actually draws: it waits for the previous
    // frame, records a clear into the acquired swapchain image, submits it with
    // the semaphores wired up, and presents.
    //
    // The semaphore wiring is the whole correctness story and is copied from
    // NRI's own usage example (NRISwapChain.h): acquireSemaphore is WAITED on
    // with stage COLOR_ATTACHMENT, and releaseSemaphore is SIGNALLED - so
    // presenting cannot start before the clear finishes, and the clear cannot
    // start before the image is free.
    // -----------------------------------------------------------------------
    bool C::PresentWindow(void* window, uint64_t targetId) {
        auto it = surfaces.find(window);
        if (it == surfaces.end()) return false;
        Surface& s = it->second;

        // ---- which target ------------------------------------------------
        // Id 0 is the window's own target. Any other id names a RenderTexture.
        // An unknown id falls back to the window's own rather than failing the
        // frame: a target destroyed mid-frame should not black the window.
        Target* t = nullptr;
        if (targetId == 0) {
            t = &s.own;
        } else {
            auto found = targets.find(targetId);
            t = (found == targets.end()) ? &s.own : &found->second;
        }
        Target& target = *t;

        // PRIME_TRACE: per-frame marker, flushed. Gated separately from
        // PRIME_PIXELS so a pixel proof stays quiet. A stall is silent (no
        // error, no log line), so the only way to see where one stopped is a
        // line per frame - and fflush, because stdout to a file is
        // block-buffered and a stalled run would otherwise show nothing.
        //
        // PRIME_TRACE: the frame clock, so each stage reports its own cost.
        // ~1 frame/second is far too slow for a triangle, and NRI's acquire
        // timeout is exactly 1 second, so this says which call is spending it.
        auto frameStart = std::chrono::steady_clock::now();
        auto msSince = [&frameStart]() {
            return (long long)std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - frameStart).count();
        };
        if (getenv("PRIME_TRACE")) {
            static int f = 0;
            printf("[Atmosphere] [frame %d] enter\n", ++f);
            fflush(stdout);
        }

        // ---- follow the window size ----------------------------------------
        // The surface does NOT always report OUT_OF_DATE for a size change. It
        // didn't here: the window became 2560x1440 while the swapchain stayed
        // 500x500 and every acquire kept returning SUCCESS, so the image was
        // simply the wrong size and nothing rebuilt it. Checking the window
        // directly is what makes the swapchain track the window.
        //
        // SDL_GetWindowSizeInPixels, not SDL_GetWindowSize: pixels are what the
        // swapchain is measured in, and the two differ on a scaled display.
        int winW = 0, winH = 0;
        SDL_GetWindowSizeInPixels((SDL_Window*)window, &winW, &winH);
        if (winW > 0 && winH > 0 && ((uint32_t)winW != s.width || (uint32_t)winH != s.height)) {
            // Rebuild and KEEP GOING: the rebuild is cheap now (pipelines and
            // the other format-bound resources survive it), so this frame is
            // drawn at the new size immediately instead of skipping a frame.
            // An earlier version coalesced sizes and waited for the size to
            // hold still - which froze the content during an interactive drag
            // until the mouse paused. Drawing every step is what makes the
            // window follow the mouse.
            if (!RebuildSwapChain(s, window)) return false;
        }

        // Wait for the PREVIOUS frame before touching the command buffer: the
        // GPU may still be reading it. The fence starts at 0, so the first frame
        // returns immediately.
        if (s.frameValue > 0) core.Wait(*s.frameFence, s.frameValue);
        // PRIME_TRACE: how long the fence wait took.
        if (getenv("PRIME_TRACE")) { printf("[Atmosphere] [t] fence %lldms\n", msSince()); fflush(stdout); }

        // Safe to reset now: nothing in flight is reading this memory.
        core.ResetCommandAllocator(*s.commandAllocator);

        // ---- vector batch upload ------------------------------------------
        // Safe here: the fence wait above means the previous frame is done
        // reading the dynamic vertex buffer, and this frame's recording has
        // not started. Map -> copy -> unmap, then the draw below uses it.
        //
        // WINDOW BORDER: every window's own target gets a 3px #008cff frame
        // drawn on top of everything, appended after the app's vertices so
        // painter's order puts it last. It is window chrome, not content, so
        // RenderTexture targets (not the window's own) do not get it. Drawing
        // it into the target (rather than only in the composite pass) means
        // the pixel readback sees it too, and a window that draws nothing
        // still shows its border.
        std::vector<VectorVertex> uploadVertices;
        uploadVertices.reserve(vectorBatch.size() + 24);
        uploadVertices.insert(uploadVertices.end(), vectorBatch.begin(), vectorBatch.end());
        if (&target == &s.own && s.width > 0 && s.height > 0) {
            const float w = (float)s.width, h = (float)s.height;
            const float bw = 3.0f;
            const float br = 0.0f, bg = 140.0f / 255.0f, bb = 1.0f;   // #008cff
            auto quad = [&](float x0, float y0, float x1, float y1) {
                VectorVertex v[6] = {
                    {x0, y0, br, bg, bb, 1.0f}, {x1, y0, br, bg, bb, 1.0f}, {x1, y1, br, bg, bb, 1.0f},
                    {x0, y0, br, bg, bb, 1.0f}, {x1, y1, br, bg, bb, 1.0f}, {x0, y1, br, bg, bb, 1.0f},
                };
                uploadVertices.insert(uploadVertices.end(), v, v + 6);
            };
            quad(0.0f, 0.0f, w, bw);              // top
            quad(0.0f, h - bw, w, h);             // bottom
            quad(0.0f, bw, bw, h - bw);           // left
            quad(w - bw, bw, w, h - bw);          // right
        }

        uint32_t vectorVertexCount = 0;
        if (!uploadVertices.empty()) {
            vectorVertexCount = (uint32_t)uploadVertices.size();
            if (EnsureVectorBuffer(vectorVertexCount)) {
                uint64_t bytes = (uint64_t)vectorVertexCount * sizeof(VectorVertex);
                void* mapped = core.MapBuffer(*vectorBuffer, 0, bytes);
                if (mapped) {
                    memcpy(mapped, uploadVertices.data(), (size_t)bytes);
                    core.UnmapBuffer(*vectorBuffer);
                } else {
                    OS::IO::O::log("Atmosphere", "PresentWindow", "MapBuffer failed");
                    vectorVertexCount = 0;
                }
            } else {
                vectorVertexCount = 0;
            }
        }

        // ---- text/image batch upload ---------------------------------------
        // All runs are uploaded into one dynamic buffer back to back; the draw
        // loop below re-binds the descriptor set per run and offsets the
        // vertex buffer, so text and images on different textures can share a
        // frame.
        uint32_t textVertexCount = 0;
        std::vector<uint32_t> textRunFirstVertex;
        std::vector<uint32_t> textRunVertexCount;
        std::vector<uint64_t> textRunTexture;
        if (!textRuns.empty()) {
            uint32_t total = 0;
            for (const TextRun& run : textRuns) {
                textRunFirstVertex.push_back(total);
                textRunVertexCount.push_back((uint32_t)run.vertices.size());
                textRunTexture.push_back(run.textureId);
                total += (uint32_t)run.vertices.size();
            }
            textVertexCount = total;
            if (EnsureTextVertexBuffer(textVertexCount)) {
                uint64_t bytes = (uint64_t)textVertexCount * sizeof(TextVertex);
                void* mapped = core.MapBuffer(*textVertexBuffer, 0, bytes);
                if (mapped) {
                    uint8_t* dst = (uint8_t*)mapped;
                    for (const TextRun& run : textRuns) {
                        size_t runBytes = run.vertices.size() * sizeof(TextVertex);
                        memcpy(dst, run.vertices.data(), runBytes);
                        dst += runBytes;
                    }
                    core.UnmapBuffer(*textVertexBuffer);
                } else {
                    OS::IO::O::log("Atmosphere", "PresentWindow", "MapBuffer (text) failed");
                    textVertexCount = 0;
                }
            } else {
                textVertexCount = 0;
            }
        }

        // Acquire the next image. OUT_OF_DATE means the window changed size and
        // the swapchain has to be rebuilt; NOT_READY means try again next frame.
        // Neither is fatal, which is why this returns false instead of throwing.
        uint32_t textureIndex = 0;
        nri::Result acquire = swapChainApi.AcquireNextTexture(*s.swapChain, *s.acquireSemaphore, textureIndex);
        // PRIME_TRACE: how long the acquire took. A timed-out acquire burns NRI's
        // NRI_TIMEOUT_PRESENT (1000ms) and still reports SUCCESS, because
        // VK_TIMEOUT is +2 and NRI only fails on negatives.
        if (getenv("PRIME_TRACE")) { printf("[Atmosphere] [t] acquire %lldms\n", msSince()); fflush(stdout); }
        // PRIME_TRACE: the acquire result. Repeated NOT_READY is a different
        // fault from a block inside the acquire itself.
        if (getenv("PRIME_TRACE")) {
            printf("[Atmosphere] [acquire] result=%d image=%u s=%ux%u\n",
                   (int)acquire, textureIndex, s.width, s.height);
            fflush(stdout);
        }
        // OUT_OF_DATE means the surface changed size and the swapchain must be
        // rebuilt; NOT_READY means try again next frame. Neither is fatal.
        if (acquire == nri::Result::OUT_OF_DATE) {
            RebuildSwapChain(s, window);
            return false;
        }
        if (acquire == nri::Result::NOT_READY) return false;
        if (acquire != nri::Result::SUCCESS) {
            OS::IO::O::log("Atmosphere", "PresentWindow", "AcquireNextTexture failed ('%d')", (int)acquire);
            return false;
        }

        // ---- FROM HERE THE IMAGE IS ACQUIRED --------------------------------
        // An acquired image is not given back to the swapchain until it is
        // presented, and acquireSemaphore stays signalled until a submit waits
        // on it. So ANY early return from here holds BOTH: with three images,
        // three such returns and the next acquire blocks forever inside
        // AcquireNextImage2KHR (wchan drm_syncobj_array_wait_timeout) with no
        // error anywhere - a silently frozen window. Measured: a stall with 0
        // presents after the startup rebuilds.
        //
        // Nothing here releases them, so every bail below rebuilds the
        // swapchain, which destroys the images and the semaphores together.
        // Rare paths, so the cost of a rebuild does not matter.
        if (textureIndex >= 8) { RebuildSwapChain(s, window); return false; }
        uint32_t textureNum = 0;
        const nri::Texture* const* textures = swapChainApi.GetSwapChainTextures(*s.swapChain, textureNum);
        if (textureIndex >= textureNum) { RebuildSwapChain(s, window); return false; }

        if (!s.imageViews[textureIndex]) {
            nri::TextureViewDesc viewDesc = {};
            viewDesc.texture = textures[textureIndex];
            viewDesc.type = nri::TextureView::COLOR_ATTACHMENT;
            viewDesc.mipNum = nri::REMAINING;
            viewDesc.layerNum = nri::REMAINING;
            viewDesc.planes = nri::PlaneBits::COLOR;
            if (core.CreateTextureView(viewDesc, s.imageViews[textureIndex]) != nri::Result::SUCCESS) {
                OS::IO::O::log("Atmosphere", "PresentWindow", "CreateTextureView failed");
                s.imageViews[textureIndex] = nullptr;
                RebuildSwapChain(s, window);
                return false;
            }
        }

        // The target's colour and depth planes, once per target lifetime. This
        // must come BEFORE the pipelines below: they are built against the
        // colour plane's format, and it is the image's format that the plane
        // takes, so both agree by construction.
        if (!target.resourcesTried) {
            target.resourcesTried = true;
            CreateTargetResources(target, textures[textureIndex]);
        }

        // The pipeline is built once, on the first frame that got this far -
        // by now an image exists, so its format is known. pipelineTried makes
        // it one attempt: a failure is not retried every frame, and the clear
        // still presents without a triangle.
        if (!target.pipelineTried) {
            target.pipelineTried = true;
            CreateTrianglePipeline(target, textures[textureIndex]);
        }

        // The vector pipeline, same one-attempt rule and its own flag.
        if (!target.vectorTried) {
            target.vectorTried = true;
            CreateVectorPipeline(target, textures[textureIndex]);
        }

        // The text pipeline, same rule.
        if (!target.textTried) {
            target.textTried = true;
            CreateTextPipeline(target, textures[textureIndex]);
        }

        // The composite's resources, same one-attempt rule and its own flag. The
        // set points at the target's sampling view, so it lives and dies with the
        // target - a rebuild resets compositeTried along with the rest.
        if (!target.compositeTried) {
            target.compositeTried = true;
            CreateCompositeResources(target, textures[textureIndex]);
        }

        // ---- record the scene pass -----------------------------------------
        if (core.BeginCommandBuffer(*s.commandBuffer, nullptr) != nri::Result::SUCCESS) {
            OS::IO::O::log("Atmosphere", "PresentWindow", "BeginCommandBuffer failed");
            return false;
        }

        // ---- BARRIER: -> attachment ----------------------------------------
        // The scene pass attaches the target as a COLOUR_ATTACHMENT. NRI takes an
        // attachment's layout from its view, but it does not MOVE the texture
        // there, so the transition is ours.
        //
        // before is UNDEFINED, not SHADER_RESOURCE: the scene CLEARs the target
        // every frame, so its previous contents are irrelevant - and UNDEFINED is
        // the only value that is also correct on the very first frame, when the
        // texture really has no layout yet.
        nri::TextureBarrierDesc toAttachment = {};
        toAttachment.texture = target.colourTexture;
        toAttachment.before.access = nri::AccessBits::NONE;
        toAttachment.before.layout = nri::Layout::UNDEFINED;
        toAttachment.before.stages = nri::StageBits::NONE;
        toAttachment.after.access = nri::AccessBits::COLOR_ATTACHMENT_WRITE;
        toAttachment.after.layout = nri::Layout::COLOR_ATTACHMENT;
        toAttachment.after.stages = nri::StageBits::COLOR_ATTACHMENT;
        toAttachment.mipNum = 1;
        toAttachment.layerNum = 1;
        toAttachment.planes = nri::PlaneBits::COLOR;

        nri::BarrierDesc toAttachmentBarrier = {};
        toAttachmentBarrier.textures = &toAttachment;
        toAttachmentBarrier.textureNum = 1;
        core.CmdBarrier(*s.commandBuffer, toAttachmentBarrier);

        nri::AttachmentDesc colour = {};
        // THE TARGET IS OURS NOW. The scene draws into target.colourView, not into the
        // acquired swapchain image - the composite pass puts it on screen. That
        // one line is the whole decoupling: what a pass renders into is a texture
        // this engine owns, so a later pass can read it.
        colour.descriptor = target.colourView;
        // CLEAR wipes whatever the target last held; STORE keeps the result for
        // the composite pass to read.
        colour.loadOp = nri::LoadOp::CLEAR;
        colour.storeOp = nri::StoreOp::STORE;
        colour.clearValue.color.f = { target.r, target.g, target.b, 1.0f };

        // ---- DEPTH ATTACHMENT ----------------------------------------------
        // CLEARED TO 1.0, which is the FAR plane in this engine's depth range
        // (0 near .. 1 far). Every fragment drawn is nearer than 1.0, so it
        // passes the LESS test - with the buffer cleared to 0 instead, nothing
        // would ever draw. STORE keeps it, so a later pass can read it.
        nri::AttachmentDesc depth = {};
        depth.descriptor = target.depthView;
        depth.loadOp = nri::LoadOp::CLEAR;
        depth.storeOp = nri::StoreOp::STORE;
        depth.clearValue.depthStencil.depth = 1.0f;
        depth.clearValue.depthStencil.stencil = 0;

        nri::RenderingDesc rendering = {};
        rendering.colors = &colour;
        rendering.colorNum = 1;
        rendering.depth = depth;
        core.CmdBeginRendering(*s.commandBuffer, rendering);

        // The draw itself, inside the rendering scope so it lands in this
        // attachment. Three vertices, no buffer, no index - the vertex shader
        // makes the triangle from SV_VertexID alone.
        if (target.trianglePipeline) {
            core.CmdSetPipeline(*s.commandBuffer, *target.trianglePipeline);

            // ---- viewport and scissor -------------------------------------
            // A pipeline carries NO viewport: both are dynamic state, and with
            // none set the rasteriser has an empty viewport and clips every
            // pixel. This was why the first triangle drew nothing at all - the
            // frame stayed the bare clear colour, with no error anywhere.
            //
            // SIZE COMES FROM THE IMAGE, NOT s.width/s.height. The two differ:
            // NRI overrides the requested extent with the surface's
            // currentExtent (SwapChainVK.hpp:321), and at attach time the X11
            // window was still 500x500 because SDL_SetWindowSize had only just
            // been called and the window manager had not applied it yet. So the
            // images are 500x500 while s.width is 2560x1440, and a viewport of
            // s.width put the triangle at pixel 1280,720 - outside the image,
            // clipped entirely. Measured: img0=500x500 s=2560x1440.
            //
            // originBottomLeft is FALSE, which makes NRI flip the viewport for
            // us (CommandBufferVK.hpp:1547: "Origin top-left requires flipping",
            // out.height = -in.height). Vulkan's clip space is Y-DOWN; the
            // engine is right-handed and Y-UP (math.hpp:162). With the flip,
            // clip Y = +1 lands at the top of the image, which is what the
            // shader's corner comments assume.
            //
            // MEASURED with `true`: the red apex (clip y = -0.7, commented
            // "bottom") appeared at the TOP of the image - the picture was
            // upside down. The flip is what makes the comments true.
            //
            // SIZE COMES FROM THE TARGET NOW, not the image. The scene draws
            // into the target's colour plane, so the viewport is the target's
            // size - a RenderTexture can be 512x512 while the window is
            // 2560x1440, and a viewport of the image size would scale the scene
            // to the wrong extent inside the target. (The COMPOSITE pass still
            // sizes from the image, because that pass draws onto the swapchain.)
            //
            // The two are the same for the window's own target by construction:
            // CreateTargetResources copies the image's size onto it when
            // followWindow is set, so the plain-window frame is unchanged.
            nri::Viewport viewport = {};
            viewport.width = (float)target.width;
            viewport.height = (float)target.height;
            viewport.depthMin = 0.0f;
            viewport.depthMax = 1.0f;
            viewport.originBottomLeft = false;
            core.CmdSetViewports(*s.commandBuffer, &viewport, 1);

            nri::Rect scissor = {};
            scissor.width = target.width;
            scissor.height = target.height;
            core.CmdSetScissors(*s.commandBuffer, &scissor, 1);

            nri::DrawDesc draw = {};
            // SIX vertices, not three: two triangles, one near and one far, so
            // the depth test has something to actually decide. One triangle
            // cannot show depth - whichever drew second would simply win.
            draw.vertexNum = 6;
            draw.instanceNum = 1;
            core.CmdDraw(*s.commandBuffer, draw);
        }

        // ---- vector batch --------------------------------------------------
        // After the triangle, in painter's order. Viewport and scissor are set
        // again because the triangle block above only sets them when the
        // triangle pipeline exists.
        if (target.vectorPipeline && vectorVertexCount > 0 && vectorBuffer) {
            core.CmdSetPipeline(*s.commandBuffer, *target.vectorPipeline);
            // Root constants need the layout bound explicitly - CmdSetPipeline
            // alone does not tell the validator which layout is current.
            core.CmdSetPipelineLayout(*s.commandBuffer, nri::BindPoint::GRAPHICS,
                                      *target.vectorLayout);

            nri::Viewport viewport = {};
            viewport.width = (float)target.width;
            viewport.height = (float)target.height;
            viewport.depthMin = 0.0f;
            viewport.depthMax = 1.0f;
            viewport.originBottomLeft = false;
            core.CmdSetViewports(*s.commandBuffer, &viewport, 1);

            nri::Rect scissor = {};
            scissor.width = target.width;
            scissor.height = target.height;
            core.CmdSetScissors(*s.commandBuffer, &scissor, 1);

            nri::VertexBufferDesc vertexBuffer = {};
            vertexBuffer.buffer = vectorBuffer;
            vertexBuffer.offset = 0;
            vertexBuffer.stride = sizeof(VectorVertex);
            core.CmdSetVertexBuffers(*s.commandBuffer, 0, &vertexBuffer, 1);

            // Root constant #0: target size in pixels, for pixel -> clip.
            float viewportSize[2] = { (float)target.width, (float)target.height };
            nri::SetRootConstantsDesc constants = {};
            constants.rootConstantIndex = 0;
            constants.data = viewportSize;
            constants.size = sizeof(viewportSize);
            core.CmdSetRootConstants(*s.commandBuffer, constants);

            nri::DrawDesc vectorDraw = {};
            vectorDraw.vertexNum = vectorVertexCount;
            vectorDraw.instanceNum = 1;
            core.CmdDraw(*s.commandBuffer, vectorDraw);
        }

        // ---- text/image batch ----------------------------------------------
        // After the vector batch: UI, labels and images sit on top of the
        // canvas. One draw per texture run: pipeline/layout/viewport/scissor
        // are set once, then each run binds its own descriptor set and vertex
        // buffer offset.
        if (target.textPipeline && textVertexCount > 0 && textVertexBuffer) {
            bool pipelineSet = false;
            for (size_t run = 0; run < textRunVertexCount.size(); ++run) {
                uint64_t textureId = textRunTexture[run];
                if (textureId == 0 || textRunVertexCount[run] == 0) continue;
                auto tex = textureResources.find(textureId);
                if (tex == textureResources.end() || !tex->second.set) continue;

                if (!pipelineSet) {
                    core.CmdSetPipeline(*s.commandBuffer, *target.textPipeline);
                    core.CmdSetPipelineLayout(*s.commandBuffer, nri::BindPoint::GRAPHICS, *textLayout);

                    nri::Viewport viewport = {};
                    viewport.width = (float)target.width;
                    viewport.height = (float)target.height;
                    viewport.depthMin = 0.0f;
                    viewport.depthMax = 1.0f;
                    viewport.originBottomLeft = false;
                    core.CmdSetViewports(*s.commandBuffer, &viewport, 1);

                    nri::Rect scissor = {};
                    scissor.width = target.width;
                    scissor.height = target.height;
                    core.CmdSetScissors(*s.commandBuffer, &scissor, 1);

                    float viewportSize[2] = { (float)target.width, (float)target.height };
                    nri::SetRootConstantsDesc constants = {};
                    constants.rootConstantIndex = 0;
                    constants.data = viewportSize;
                    constants.size = sizeof(viewportSize);
                    core.CmdSetRootConstants(*s.commandBuffer, constants);
                    pipelineSet = true;
                }

                nri::SetDescriptorSetDesc setBind = {};
                setBind.setIndex = 0;
                setBind.descriptorSet = tex->second.set;
                setBind.bindPoint = nri::BindPoint::GRAPHICS;
                core.CmdSetDescriptorSet(*s.commandBuffer, setBind);

                nri::VertexBufferDesc vertexBuffer = {};
                vertexBuffer.buffer = textVertexBuffer;
                vertexBuffer.offset = (uint64_t)textRunFirstVertex[run] * sizeof(TextVertex);
                vertexBuffer.stride = sizeof(TextVertex);
                core.CmdSetVertexBuffers(*s.commandBuffer, 0, &vertexBuffer, 1);

                nri::DrawDesc textDraw = {};
                textDraw.vertexNum = textRunVertexCount[run];
                textDraw.instanceNum = 1;
                core.CmdDraw(*s.commandBuffer, textDraw);
            }
        }

        core.CmdEndRendering(*s.commandBuffer);

        // ---- COMPOSITE -----------------------------------------------------
        // The scene is finished in the colour target; put it on screen. Same
        // command buffer, so the barrier and the draw land in submission order
        // with everything above and there is no second submit to wire.
        RecordComposite(s, target, textureIndex, textures[textureIndex]);

        // ---- ANIMATE_PIXELS: readback proof --------------------------------
        // Env-gated, one frame (the 20th). The colour texture is moved to
        // GENERAL here so the host can read it after present; the pixels are
        // printed below. This is how a headless/blocked-screenshot session
        // proves the draw actually reached the target.
        static unsigned long long animateReadbackFrame = 0;
        bool pixelReadback = false;
        if (getenv("ANIMATE_PIXELS") && ++animateReadbackFrame == 20) {
            pixelReadback = true;
            nri::TextureBarrierDesc toHost = {};
            toHost.texture = target.colourTexture;
            toHost.before.access = nri::AccessBits::SHADER_RESOURCE;
            toHost.before.layout = nri::Layout::SHADER_RESOURCE;
            toHost.before.stages = nri::StageBits::FRAGMENT_SHADER;
            toHost.after.access = nri::AccessBits::HOST_READ;
            toHost.after.layout = nri::Layout::GENERAL;
            toHost.after.stages = nri::StageBits::HOST;
            toHost.mipNum = 1;
            toHost.layerNum = 1;
            toHost.planes = nri::PlaneBits::COLOR;

            nri::BarrierDesc readbackBarrier = {};
            readbackBarrier.textures = &toHost;
            readbackBarrier.textureNum = 1;
            core.CmdBarrier(*s.commandBuffer, readbackBarrier);
        }

        if (core.EndCommandBuffer(*s.commandBuffer) != nri::Result::SUCCESS) {
            OS::IO::O::log("Atmosphere", "PresentWindow", "EndCommandBuffer failed");
            return false;
        }

        // ---- submit -------------------------------------------------------
        nri::FenceSubmitDesc wait = {};
        wait.fence = s.acquireSemaphore;
        // BOTH attachment stages, not just colour: the frame now writes depth as
        // well, so the acquire has to be waited at the depth stage too or the
        // depth writes can start before the image is actually ours.
        wait.stages = nri::StageBits::COLOR_ATTACHMENT | nri::StageBits::DEPTH_STENCIL_ATTACHMENT;

        nri::FenceSubmitDesc signal[2] = {};
        signal[0].fence = s.releaseSemaphore;       // present waits on this
        signal[1].fence = s.frameFence;             // and the host waits on this
        signal[1].value = ++s.frameValue;

        const nri::CommandBuffer* buffers[1] = { s.commandBuffer };

        nri::QueueSubmitDesc submit = {};
        submit.waitFences = &wait;
        submit.waitFenceNum = 1;
        submit.commandBuffers = buffers;
        submit.commandBufferNum = 1;
        submit.signalFences = signal;
        submit.signalFenceNum = 2;

        if (core.QueueSubmit(*queue, submit) != nri::Result::SUCCESS) {
            OS::IO::O::log("Atmosphere", "PresentWindow", "QueueSubmit failed");
            return false;
        }

        // Present that image. presentId 0 = untracked presentation.
        nri::Result present = swapChainApi.QueuePresent(*s.swapChain, *s.releaseSemaphore, 0);
        // PRIME_TRACE: total frame cost to here.
        if (getenv("PRIME_TRACE")) { printf("[Atmosphere] [t] present %lldms\n", msSince()); fflush(stdout); }
        // PRIME_TRACE: the present result. A present that is not SUCCESS is what
        // holds an acquired image, and three of those block the next acquire.
        if (getenv("PRIME_TRACE")) {
            printf("[Atmosphere] [present] result=%d image=%u\n", (int)present, textureIndex);
            fflush(stdout);
        }
        // OUT_OF_DATE here means the surface went stale between the acquire and
        // the present. The frame is already submitted and the acquire semaphore
        // consumed, so a rebuild (which waits the queue idle) is safe.
        if (present == nri::Result::OUT_OF_DATE) {
            RebuildSwapChain(s, window);
            return false;
        }
        if (present == nri::Result::NOT_READY) return false;
        if (present != nri::Result::SUCCESS) {
            OS::IO::O::log("Atmosphere", "PresentWindow", "QueuePresent failed ('%d')", (int)present);
            return false;
        }

        // ---- proof --------------------------------------------------------
        // A present returning SUCCESS means the frame reached the compositor.
        // Counted, not logged every frame, and gated so it costs nothing when
        // PRIME_PIXELS is unset - the same rule the GL probe follows.
        if (getenv("PRIME_PIXELS") && ++s.presented && (s.presented == 20 || s.presented == 40)) {
            printf("[Atmosphere] [present %llu] image %u %ux%u (expected 0 76 102)\n",
                   (unsigned long long)s.presented, textureIndex, s.width, s.height);
        }

        // ---- ANIMATE_PIXELS: read the frame back ---------------------------
        if (pixelReadback) {
            core.QueueWaitIdle(queue);
            uint32_t w = target.width, h = target.height;
            std::vector<uint8_t> pixels((size_t)w * h * 4);
            nri::ReadbackTextureToHostMemoryDesc copy = {};
            copy.srcTexture = target.colourTexture;
            copy.dstData = pixels.data();
            copy.srcRegion.x = 0;
            copy.srcRegion.y = 0;
            copy.srcRegion.z = 0;
            copy.srcRegion.width = w;
            copy.srcRegion.height = h;
            copy.srcRegion.depth = 1;
            copy.srcRegion.mipOffset = 0;
            copy.srcRegion.layerOffset = 0;
            copy.srcRegion.planes = nri::PlaneBits::COLOR;
            copy.dstRowPitch = w * 4;

            nri::Result rb = core.ReadbackTextureToHostMemory(*queue, &copy, 1);
            if (rb == nri::Result::SUCCESS) {
                auto px = [&](uint32_t x, uint32_t y, const char* label) {
                    const uint8_t* p = &pixels[((size_t)y * w + x) * 4];
                    printf("[Animate] [pixel] %s (%u,%u) = %u,%u,%u,%u\n",
                           label, x, y, p[0], p[1], p[2], p[3]);
                };
                px(5, 5, "surround");
                px(210, 70, "artboard");
                px(490, 350, "blob");
                px(670, 410, "triangle");
                px(760, 360, "circle-over-triangle");

                // ASCII dump of the app-title region: proves the glyphs were
                // sampled from the atlas (bright = glyph coverage).
                printf("[Animate] [text] app title region 10..110 x 6..22:\n");
                for (uint32_t y = 6; y < 22; ++y) {
                    char line[104];
                    int n = 0;
                    for (uint32_t x = 10; x < 110; ++x) {
                        const uint8_t* p = &pixels[((size_t)y * w + x) * 4];
                        int lum = (int)p[0] + p[1] + p[2];
                        line[n++] = lum > 500 ? '#' : (lum > 150 ? '+' : ' ');
                    }
                    line[n] = '\0';
                    printf("  |%s|\n", line);
                }

                // Raw frame dump for offline inspection (e.g. a coarse ASCII
                // map of the layout, or converting to PNG).
                {
                    FILE* f = fopen("/tmp/cria_frame.ppm", "wb");
                    if (f) {
                        fprintf(f, "P6\n%u %u\n255\n", w, h);
                        for (uint32_t y = 0; y < h; ++y) {
                            for (uint32_t x = 0; x < w; ++x) {
                                const uint8_t* p = &pixels[((size_t)y * w + x) * 4];
                                fwrite(p, 1, 3, f);
                            }
                        }
                        fclose(f);
                    }
                }
                fflush(stdout);
            } else {
                printf("[Atmosphere] [readback] ReadbackTextureToHostMemory failed (%d)\n", (int)rb);
                fflush(stdout);
            }
        }
        return true;
    }
}