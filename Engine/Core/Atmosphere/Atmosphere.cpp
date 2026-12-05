
#include "Atmosphere.hpp"
#include <cstdint>
#include <cinttypes>
#include <cstdlib>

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
        // VSYNC: no tearing. Without it the frame can be shown mid-render.
        desc.flags = nri::SwapChainBits::VSYNC;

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

        // The host fence that tells us when the GPU has finished a frame.
        // initialValue 0 makes it a normal (non-swapchain) fence: it is waited
        // on with an increasing value, not signalled as a binary semaphore.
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

        s.width = width;
        s.height = height;
        OS::IO::O::log("Atmosphere", "CreateSwapChain", "Swapchain %ux%u", width, height);
        return true;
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
        // Record the clear colour BEFORE CreateSwapChain so a failed create
        // leaves nothing half-set.
        s.r = r; s.g = g; s.b = b;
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
    bool C::PresentWindow(void* window) {
        auto it = surfaces.find(window);
        if (it == surfaces.end()) return false;
        Surface& s = it->second;

        // Wait for the PREVIOUS frame before touching the command buffer: the
        // GPU may still be reading it. The fence starts at 0, so the first frame
        // returns immediately.
        if (s.frameValue > 0) core.Wait(*s.frameFence, s.frameValue);

        // Safe to reset now: nothing in flight is reading this memory.
        core.ResetCommandAllocator(*s.commandAllocator);

        // Acquire the next image. OUT_OF_DATE means the window changed size and
        // the swapchain has to be rebuilt; NOT_READY means try again next frame.
        // Neither is fatal, which is why this returns false instead of throwing.
        uint32_t textureIndex = 0;
        nri::Result acquire = swapChainApi.AcquireNextTexture(*s.swapChain, *s.acquireSemaphore, textureIndex);
        if (acquire == nri::Result::OUT_OF_DATE || acquire == nri::Result::NOT_READY) return false;
        if (acquire != nri::Result::SUCCESS) {
            OS::IO::O::log("Atmosphere", "PresentWindow", "AcquireNextTexture failed ('%d')", (int)acquire);
            return false;
        }

        // A colour attachment needs a VIEW, and the swapchain hands out
        // textures. Make one per image, once, and keep it - creating a view per
        // frame would be wasted work.
        if (textureIndex >= 8) return false;
        if (!s.imageViews[textureIndex]) {
            uint32_t textureNum = 0;
            const nri::Texture* const* textures = swapChainApi.GetSwapChainTextures(*s.swapChain, textureNum);
            if (textureIndex >= textureNum) return false;

            nri::TextureViewDesc viewDesc = {};
            viewDesc.texture = textures[textureIndex];
            viewDesc.type = nri::TextureView::COLOR_ATTACHMENT;
            viewDesc.mipNum = nri::REMAINING;
            viewDesc.layerNum = nri::REMAINING;
            viewDesc.planes = nri::PlaneBits::COLOR;
            if (core.CreateTextureView(viewDesc, s.imageViews[textureIndex]) != nri::Result::SUCCESS) {
                OS::IO::O::log("Atmosphere", "PresentWindow", "CreateTextureView failed");
                s.imageViews[textureIndex] = nullptr;
                return false;
            }
        }

        // ---- record the clear ---------------------------------------------
        if (core.BeginCommandBuffer(*s.commandBuffer, nullptr) != nri::Result::SUCCESS) {
            OS::IO::O::log("Atmosphere", "PresentWindow", "BeginCommandBuffer failed");
            return false;
        }

        nri::AttachmentDesc colour = {};
        colour.descriptor = s.imageViews[textureIndex];
        // CLEAR wipes whatever the image last held; STORE keeps the result for
        // the compositor to pick up on present.
        colour.loadOp = nri::LoadOp::CLEAR;
        colour.storeOp = nri::StoreOp::STORE;
        colour.clearValue.color.f = { s.r, s.g, s.b, 1.0f };

        nri::RenderingDesc rendering = {};
        rendering.colors = &colour;
        rendering.colorNum = 1;
        core.CmdBeginRendering(*s.commandBuffer, rendering);
        core.CmdEndRendering(*s.commandBuffer);

        if (core.EndCommandBuffer(*s.commandBuffer) != nri::Result::SUCCESS) {
            OS::IO::O::log("Atmosphere", "PresentWindow", "EndCommandBuffer failed");
            return false;
        }

        // ---- submit -------------------------------------------------------
        nri::FenceSubmitDesc wait = {};
        wait.fence = s.acquireSemaphore;
        wait.stages = nri::StageBits::COLOR_ATTACHMENT;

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
        if (present == nri::Result::OUT_OF_DATE || present == nri::Result::NOT_READY) return false;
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
        return true;
    }
}