
#pragma once

#include "../../../third_party/NRI/Include/NRI.h"
#include "../../../third_party/NRI/Include/Extensions/NRIDeviceCreation.h"
#include "../../../third_party/NRI/Include/Extensions/NRISwapChain.h"
#include "../../../third_party/NRI/Include/Extensions/NRIHelper.h"
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>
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

    // Where the .spv shader files are read from. Defaults to the path relative
    // to Prime-Engine's own root, which is the cwd of its own binary. An app
    // that links Prime-Engine from elsewhere (a submodule, say) sets this to
    // its copy's directory before Initialize, instead of the shader load
    // failing silently on a path that only exists in the engine's repo.
    static std::string& ShaderRoot() {
        static std::string root = "Engine/Core/Atmosphere/Shaders/";
        return root;
    }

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
    //
    // targetId 0 means the window's OWN target - the default, and what every
    // existing caller gets. Any other id is a RenderTexture the frame renders
    // into first and then composites onto the window, so a camera stack or a
    // post chain can own its destination instead of the window owning it.
    bool PresentWindow(void* window, uint64_t targetId = 0);

    // ---- targets --------------------------------------------------------
    // A target is a place to render. It owns its colour and depth planes and
    // everything that draws into them, so nothing outside Atmosphere has to
    // know what a target is made of.
    //
    // Returns 0 on failure. Resources are made LAZILY on the first frame that
    // presents to the target, because the format has to come from a real
    // swapchain image (the surface picks it; a mismatched attachment is
    // rejected).
    uint64_t CreateTarget(uint32_t width, uint32_t height, float r, float g, float b);
    void DestroyTarget(uint64_t targetId);

    // Push a target's size and clear colour in from outside, once a frame.
    //
    // WHY EVERY FRAME and not only in CreateTarget: a node sets its fields BY
    // NAME through reflection, which writes the member directly and never calls
    // a setter. CreateTarget runs in OnReady - before the owner has had a chance
    // to write the fields - so a target made only there would keep the default
    // size and colour forever while GetProperty read the new values back. That is
    // the exact bug Transform3D and Viewpoint hit; the fix is the same shape.
    //
    // A changed SIZE frees the planes so the next frame re-makes them at the new
    // extent; a changed COLOUR is just a field, since the clear reads it every
    // frame. Unknown id is a no-op.
    void ConfigureTarget(uint64_t targetId, uint32_t width, uint32_t height,
                         float r, float g, float b);

    // ---- vector batch ---------------------------------------------------
    // Solid-colour 2D triangles for the vector renderer. The app fills this
    // CPU batch before PresentWindow; the frame uploads it once and draws it
    // in the scene pass after the triangle, in submission order (painter's
    // algorithm: depth test off, alpha blending on).
    //
    // Vertices are in TARGET PIXELS, top-left origin, y down - the space the
    // editor's canvas and UI already work in. The shader converts to clip
    // space with the target size, passed as root constant #0.
    struct VectorVertex {
        float x, y;          // target pixels
        float r, g, b, a;    // straight (non-premultiplied) colour
    };
    void ClearVectorBatch() { vectorBatch.clear(); }
    void AddVectorVertices(const VectorVertex* verts, uint32_t count) {
        vectorBatch.insert(vectorBatch.end(), verts, verts + count);
    }
    size_t VectorBatchSize() const { return vectorBatch.size(); }

    // ---- textured quads (text / UI images) --------------------------------
    // A sampled RGBA8 texture uploaded from host pixels (e.g. the font atlas).
    // Returns 0 on failure. The texture stays in SHADER_RESOURCE layout and
    // is bound at descriptor set 0 (sampler binding 0, texture binding 1).
    uint64_t CreateTexture(uint32_t width, uint32_t height, const uint8_t* rgbaPixels);
    void DestroyTexture(uint64_t textureId);

    struct TextVertex {
        float x, y;         // target pixels
        float u, v;         // texture UV
        float r, g, b, a;   // colour
    };
    void ClearTextBatch() { textRuns.clear(); }
    // The batch can span several textures: SetTextTexture selects which one
    // subsequent AddTextVertices calls use, and a texture change starts a new
    // run. That lets text (font atlas) and images (icon textures) share a frame.
    void AddTextVertices(const TextVertex* verts, uint32_t count) {
        if (count == 0) return;
        if (textRuns.empty() || textRuns.back().textureId != textTextureId) {
            textRuns.push_back(TextRun{textTextureId, {}});
        }
        std::vector<TextVertex>& run = textRuns.back().vertices;
        run.insert(run.end(), verts, verts + count);
    }
    // Which texture subsequent AddTextVertices calls draw with.
    void SetTextTexture(uint64_t textureId) { textTextureId = textureId; }
    size_t TextBatchSize() const {
        size_t n = 0;
        for (const TextRun& run : textRuns) n += run.vertices.size();
        return n;
    }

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

        // ---- TARGET --------------------------------------------------------
        // Everything a pass renders into, and everything that draws into it.
        // A Surface (below) is a WINDOW; a Target is a PLACE TO RENDER. Keeping
        // them apart is what lets a frame render somewhere other than the
        // window: the target is chosen per frame, the window only receives the
        // finished composite.
        //
        // The size and clear colour live here, not on the surface, because they
        // are properties of the target - a RenderTexture keeps its own size no
        // matter how the window is resized.
        struct Target {
            uint32_t width = 0, height = 0;
            float r = 0.0f, g = 0.0f, b = 0.0f;

            // Follows the window size each frame while true. True for a window's
            // own target, false for a RenderTexture, which keeps its own size.
            bool followWindow = false;

            // Whether the colour/depth planes have been made. One attempt: a
            // failure is not retried every frame. Reset by DestroyTargetResources.
            bool resourcesTried = false;

            // ---- DEPTH -------------------------------------------------------
            // The depth plane the frame is tested against. A swapchain gives
            // colour images only, so this texture is OWNED here - the frame no
            // longer draws into something the swapchain handed us.
            nri::Texture* depthTexture = nullptr;
            nri::Descriptor* depthView = nullptr;

            // ---- COLOUR ------------------------------------------------------
            // The scene draws HERE, and a composite pass samples it onto the
            // swapchain image.
            //
            // TWO views over one texture, because a texture cannot be both an
            // attachment and a shader resource at once: colourView is the render
            // target, colourSampleView is what the composite pass reads. A
            // barrier between the passes moves the texture from one to the other.
            //
            // Made in CreateTargetResources, not CreateSwapChain, because the
            // FORMAT has to come from a real swapchain image - the surface picks
            // it and a mismatched attachment is rejected.
            nri::Texture* colourTexture = nullptr;
            nri::Descriptor* colourView = nullptr;
            nri::Descriptor* colourSampleView = nullptr;

            // The triangle pipeline, built once against THIS target's colour
            // format. A pipeline is format-bound: a colour attachment of the
            // wrong format is rejected, so it cannot be shared between targets.
            nri::PipelineLayout* pipelineLayout = nullptr;
            nri::Pipeline* trianglePipeline = nullptr;
            bool pipelineTried = false;   // one attempt, success or not

            // The vector pipeline (solid-colour 2D triangles), built once
            // against THIS target's colour format, same one-attempt rule.
            nri::PipelineLayout* vectorLayout = nullptr;
            nri::Pipeline* vectorPipeline = nullptr;
            bool vectorTried = false;

            // The text pipeline (textured alpha-blended quads). It uses the
            // global text layout, so only the pipeline is per-target.
            nri::Pipeline* textPipeline = nullptr;
            bool textTried = false;

            // The sampler and descriptor set the composite pass binds. The set
            // points at colourSampleView, so it is re-made whenever the target is.
            nri::Descriptor* compositeSampler = nullptr;
            nri::DescriptorPool* compositePool = nullptr;
            nri::DescriptorSet* compositeSet = nullptr;
            nri::PipelineLayout* compositeLayout = nullptr;
            nri::Pipeline* compositePipeline = nullptr;
            bool compositeTried = false;  // ditto, for the composite resources
        };
        // Keyed by id. Id 0 is the window's own target and is never in this map:
        // it lives on the Surface so a plain window costs no extra lookup.
        std::unordered_map<uint64_t, Target> targets;
        uint64_t nextTargetId = 1;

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

            // This window's OWN target - id 0. Every window has one, and it is
            // what a caller that never names a target renders into.
            Target own;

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
        };
        std::unordered_map<void*, Surface> surfaces;

        // ---- VECTOR BATCH ---------------------------------------------------
        // The CPU batch the app fills each frame, and the dynamic vertex
        // buffer it is uploaded into. One buffer shared by every target: the
        // vertex format is the same, and only the pipeline is target-bound.
        std::vector<VectorVertex> vectorBatch;
        nri::Buffer* vectorBuffer = nullptr;
        uint64_t vectorBufferCapacity = 0;

        // ---- TEXT BATCH / TEXTURES ------------------------------------------
        // A texture uploaded from host pixels plus its sampling view and
        // descriptor set. Ids are stable; 0 means "none".
        struct TextureResource {
            nri::Texture* texture = nullptr;
            nri::Descriptor* view = nullptr;
            nri::DescriptorSet* set = nullptr;
            uint32_t width = 0, height = 0;
        };
        std::unordered_map<uint64_t, TextureResource> textureResources;
        uint64_t nextTextureId = 1;

        // One run per texture: contiguous vertices sharing textTextureId.
        struct TextRun {
            uint64_t textureId = 0;
            std::vector<TextVertex> vertices;
        };
        std::vector<TextRun> textRuns;
        nri::Buffer* textVertexBuffer = nullptr;
        uint64_t textVertexBufferCapacity = 0;
        uint64_t textTextureId = 0;   // texture selected by SetTextTexture

        // Global (not target-bound) text resources: sampler (a descriptor),
        // pipeline layout with one descriptor set (sampler+texture) and root
        // constant #0, and the descriptor pool the per-texture sets come from.
        nri::Descriptor* textSampler = nullptr;
        nri::PipelineLayout* textLayout = nullptr;
        nri::DescriptorPool* texturePool = nullptr;

        bool Enumerate();
        bool CreateDevice();

        // Builds the global text sampler / layout / descriptor pool, lazily.
        bool CreateTextResources();

        // Builds the text pipeline against one target's colour format.
        bool CreateTextPipeline(Target& t, const nri::Texture* image);

        // Makes sure the dynamic text vertex buffer can hold vertexCount
        // vertices, growing it if needed.
        bool EnsureTextVertexBuffer(uint32_t vertexCount);

        // Transitions a fresh texture to GENERAL/HOST_WRITE, uploads the
        // pixels synchronously, then moves it to SHADER_RESOURCE.
        bool UploadTexture(TextureResource& r, uint32_t width, uint32_t height,
                           const uint8_t* rgbaPixels);

        // Builds the vector pipeline (vertex input + root constants + alpha
        // blend) against one target's colour format. One attempt, like the
        // triangle pipeline.
        bool CreateVectorPipeline(Target& t, const nri::Texture* image);

        // Makes sure the dynamic vertex buffer can hold vertexCount vertices,
        // growing it if needed.
        bool EnsureVectorBuffer(uint32_t vertexCount);

        bool CreateSwapChain(Surface& s, void* display, void* surface,
                             uint64_t x11Window, int kind, uint32_t width, uint32_t height);

        // Builds a target's colour and depth planes and both colour views.
        // Called lazily, once per target lifetime, from the first frame that
        // renders into it - the format has to come from a real image.
        bool CreateTargetResources(Target& t, const nri::Texture* image);

        // Frees a target's resources. Order matters throughout: views before
        // textures, pipeline before layout, set before pool.
        void DestroyTargetResources(Target& t);

        // Frees only the SIZE-bound resources (colour/depth planes and views).
        // Pipelines, layouts, sampler, pool and set are format-bound and stay
        // alive across a resize; CreateTargetResources re-points the composite
        // set at the new sampling view.
        void ReleaseTargetSizeResources(Target& t);

        // Builds the triangle pipeline against the format of one target's colour
        // plane. Called once, lazily - a pipeline needs the format.
        bool CreateTrianglePipeline(Target& t, const nri::Texture* image);

        // ---- COMPOSITE -----------------------------------------------------
        // Builds the sampler, the descriptor set and the composite pipeline.
        // Called once per target lifetime, from the first frame that gets far
        // enough to know the image format.
        bool CreateCompositeResources(Target& t, const nri::Texture* image);

        // The final pass: sample the target's colour onto the swapchain image.
        // Between it and the scene pass sits the barrier that makes the target
        // readable - see PresentWindow.
        void RecordComposite(Surface& s, Target& t, uint32_t textureIndex, const nri::Texture* image);

        // Rebuilds a stale swapchain. OUT_OF_DATE is not a one-off: once the
        // window manager applies a size change, EVERY frame is out of date until
        // the swapchain is recreated, so without this the window goes black and
        // never comes back. window is the SDL window, which is also the map key.
        bool RebuildSwapChain(Surface& s, void* window);
    };

}