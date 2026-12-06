
#pragma once

#include "../../../third_party/NRI/Include/NRI.h"
#include "../../../third_party/NRI/Include/Extensions/NRIDeviceCreation.h"
#include "../../../third_party/NRI/Include/Extensions/NRISwapChain.h"
#include "../../../third_party/NRI/Include/Extensions/NRIHelper.h"
#include <cstdint>
#include <unordered_map>
#include "../OS/IO/O/log/log.hpp"

namespace Prime::Atmosphere {

    struct C {

        static C& gI() {
            static C instance;
            return instance;
    }


    C(const C&) = delete;
    C& operator=(const C&) = delete;
    C(C&&) = delete;
    C& operator=(C&&) = delete;


    

    bool Initialize();
    void Deinitialize();

    // The device other subsystems draw through. nullptr until Initialize has
    // succeeded, so a caller checks before using it.
    nri::Device* GetDevice() const { return device; }

    // ---- presentation ---------------------------------------------------
    // WHY SEPARATE FROM Initialize: Initialize runs BEFORE Panes, so at that
    // point no window exists and no surface can be made. A window is handed in
    // later, once it does.
    //
    // kind: 0 = wayland (display + surface), 1 = xlib (display + window XID).
    // Raw pointers, because SDL already resolved them - see Panes.hpp.
    // r,g,b is the colour the frame is cleared to. It lives here rather than
    // being read back from the window each frame so the clear has no dependency
    // on Panes once attached.
    bool AttachWindow(void* window, void* display, void* surface,
                      uint64_t x11Window, int kind, uint32_t width, uint32_t height,
                      float r, float g, float b);
    void DetachWindow(void* window);

    // One frame on that window: acquire a swapchain image and present it.
    // Returns false on OUT_OF_DATE (resize) or NOT_READY, which the caller
    // handles by retrying rather than treating as fatal.
    bool PresentWindow(void* window);

    private:
        static const uint32_t aDescriptionCount = 8;
        nri::AdapterDesc aDesc[aDescriptionCount] = {};
        C() = default;
        ~C() = default;

        uint32_t chosenAdapter = UINT32_MAX;

        // Owned here and destroyed in Deinitialize. Without this member a
        // successful run leaked the whole device.
        nri::Device* device = nullptr;

        // Interfaces NRI hands out once the device exists. Fetched once, in
        // CreateDevice, and reused - nriGetInterface is not free.
        nri::CoreInterface core{};
        nri::SwapChainInterface swapChainApi{};

        // The GRAPHICS queue the swapchain presents on. Owned by the device,
        // so not destroyed here.
        nri::Queue* queue = nullptr;

        // One swapchain per window. Keyed by the SDL window pointer the caller
        // holds, because that is what it has to hand back.
        struct Surface {
            nri::SwapChain* swapChain = nullptr;
            nri::Fence* acquireSemaphore = nullptr;
            nri::Fence* releaseSemaphore = nullptr;
            uint32_t width = 0, height = 0;

            // The native handle, kept so a stale swapchain can be REBUILT.
            // OUT_OF_DATE is not a one-off: once the window manager applies the
            // size SDL asked for, the swapchain is out of date on EVERY frame
            // until it is recreated, so the handles have to survive the create
            // call. Measured: present result -2 on frame 2, then acquire -2 for
            // every frame after, with nothing ever rebuilding.
            void* nativeDisplay = nullptr;
            void* nativeSurface = nullptr;
            uint64_t nativeWindow = 0;
            int nativeKind = 0;

            // The colour this window is cleared to each frame. Stored at attach
            // time so the clear does not have to reach back into Panes.
            float r = 0.0f, g = 0.0f, b = 0.0f;

            // Recording a frame needs somewhere to record it. Allocated once
            // per window, alongside the swapchain, and reused every frame -
            // resetting a command buffer is much cheaper than re-creating one.
            nri::CommandAllocator* commandAllocator = nullptr;
            nri::CommandBuffer* commandBuffer = nullptr;

            // One view per swapchain image, made lazily on first use and kept.
            // A view is how a texture becomes a colour attachment; the swapchain
            // gives textures, not views.
            nri::Descriptor* imageViews[8] = {};

            // The host fence that says "the GPU has finished this frame". Without
            // waiting on it the command buffer would be reset while still in
            // flight. Starts at 0 and is bumped once per frame.
            nri::Fence* frameFence = nullptr;
            uint64_t frameValue = 0;

            // Frames that actually reached the compositor. Only used by the
            // PRIME_PIXELS proof, so it is not a frame counter for rendering.
            unsigned long long presented = 0;

            // The triangle pipeline, built once per window against THIS
            // window's swapchain format. A pipeline is format-bound: a colour
            // attachment of the wrong format is rejected, so it cannot be
            // shared between windows that might have different formats.
            nri::PipelineLayout* pipelineLayout = nullptr;
            nri::Pipeline* trianglePipeline = nullptr;
            bool pipelineTried = false;   // one attempt, success or not
            bool compositeTried = false;  // ditto, for the composite resources

            // ---- DEPTH -------------------------------------------------------
            // The depth plane the frame is tested against. A swapchain gives
            // colour images only, so this texture is OWNED here - and that is
            // the first half of a render target: the frame no longer draws into
            // something the swapchain handed us.
            //
            // Size-bound like the swapchain, so it is destroyed and re-made on
            // every resize, together with the swapchain.
            nri::Texture* depthTexture = nullptr;
            nri::Descriptor* depthView = nullptr;

            // ---- COLOUR TARGET -------------------------------------------------
            // The scene no longer draws straight into a swapchain image. It draws
            // into THIS, and a final pass copies it to the swapchain image. That
            // is the point the engine stops being welded to the window: a pass
            // writes to a target, and a later pass consumes it. Render-textures,
            // post effects, camera stacking and UI all need exactly that shape,
            // and this is its first instance.
            //
            // TWO views over one texture, because a texture cannot be both an
            // attachment and a shader resource at once: colourView is the render
            // target, colourSampleView is what the composite pass reads. A
            // barrier between the two passes moves the texture from one to the
            // other.
            //
            // Made in CreateCompositeResources, not CreateSwapChain, because its
            // FORMAT has to come from a real swapchain image - the surface picks
            // it and a mismatched attachment is rejected. Size-bound like the
            // swapchain all the same, so destroyed and re-made with it.
            nri::Texture* colourTexture = nullptr;
            nri::Descriptor* colourView = nullptr;
            nri::Descriptor* colourSampleView = nullptr;

            // The sampler and descriptor set the composite pass binds. One per
            // surface: the set points at colourSampleView, so it is re-made
            // whenever the target is.
            nri::Descriptor* compositeSampler = nullptr;
            nri::DescriptorPool* compositePool = nullptr;
            nri::DescriptorSet* compositeSet = nullptr;
            nri::PipelineLayout* compositeLayout = nullptr;
            nri::Pipeline* compositePipeline = nullptr;
        };
        std::unordered_map<void*, Surface> surfaces;

        bool Enumerate();
        bool CreateDevice();

        bool CreateSwapChain(Surface& s, void* display, void* surface,
                             uint64_t x11Window, int kind, uint32_t width, uint32_t height);

        // Builds the triangle pipeline against the format of one swapchain
        // image. Called once, lazily, from PresentWindow - a pipeline needs the
        // format, and the format only exists once a swapchain image does.
        bool CreateTrianglePipeline(Surface& s, const nri::Texture* image);

        // ---- COMPOSITE -----------------------------------------------------
        // Builds the colour target, its two views, the sampler, the descriptor
        // set and the composite pipeline. Called once per target lifetime, from
        // the first frame that gets far enough to know the image format.
        bool CreateCompositeResources(Surface& s, const nri::Texture* image);

        // The final pass: sample the colour target onto the swapchain image.
        // Between it and the scene pass sits the barrier that makes the target
        // readable - see PresentWindow.
        void RecordComposite(Surface& s, uint32_t textureIndex, const nri::Texture* image);

        // Rebuilds a stale swapchain. OUT_OF_DATE is not a one-off: once the
        // window manager applies a size change, EVERY frame is out of date until
        // the swapchain is recreated, so without this the window goes black and
        // never comes back. window is the SDL window, which is also the map key.
        bool RebuildSwapChain(Surface& s, void* window);
    };

}