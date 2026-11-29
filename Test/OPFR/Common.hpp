
#pragma once

// ---------------------------------------------------------------------------
// Common.hpp - the setup and draw code all four renderers share.
// ---------------------------------------------------------------------------
// WHY A BASE CLASS:
// the four renderers differ ONLY in how objects and lights are submitted. The
// program compile, the mesh upload, the light buffer, the object buffer, the
// depth state and the clear are identical. Putting them here means a difference
// in the numbers cannot be a difference in setup.
//
// WHAT SUBCLASSES OVERRIDE: exactly one function, Submit(). That is the whole
// experiment: same geometry, same shading, different submission order.
//
// WHY THE OBJECT BUFFER IS INSTANCED:
// both Forward+ and OPFR exist to reduce draw calls, so the base already draws
// instanced. A renderer that drew one object per call would measure a different
// thing.

#include "Renderer.hpp"

#include <string>
#include <vector>

namespace Prime::OPFR {

    // The shared half of every renderer. Concrete renderers implement Submit()
    // and inherit everything else.
    class Common : public Renderer {
        protected:
            int width = 0, height = 0;

            Gpu::Program program;
            Gpu::Target target;

            Shared::Mesh cube, sphere;

            // One light buffer and one object buffer, uploaded per frame. Shared
            // so a renderer cannot accidentally use a different layout.
            GLuint lightBuffer = 0;
            GLuint objectBuffer = 0;
            // The per-draw light list. Forward uses it as one run; Forward+ and
            // OPFR fill it per tile or per batch.
            GLuint listBuffer = 0;

            // Tile bookkeeping for the tiled renderers.
            int tileSizeX = 16, tileSizeY = 16;
            int tileCountX = 0, tileCountY = 0;
            GLuint tileOffsetBuffer = 0;
            GLuint tileCountBuffer = 0;
            std::vector<int> tileOffsets, tileCounts;

            Stats stats;
            std::string error;

            // Uploads objects and lights for this frame, in scene order.
            void Upload(const Scene& scene);
            // Clears colour+depth and sets the shared state (depth test, blend off).
            void BeginFrame();
            // Draws one instance range. baseInstance lets a batch be a slice of
            // the shared object buffer without re-uploading it.
            void DrawInstances(const Shared::Mesh& mesh, GLuint count, GLuint baseInstance);

            // Builds a screen-tile light list from the scene's lights: for each
            // tile, the lights whose influence reaches it. Shared by Forward+ and
            // Deferred so their lists are identical and only the shading differs.
            void BuildTileLists(const Scene& scene);

            // Resolves the program's uniform locations once and reports a
            // failure if a uniform is missing - a silently-missing uniform is a
            // black frame with no error.
            bool BindUniforms();

            GLint uViewProjection = -1, uCameraPos = -1, uLightCount = -1;
            GLint uListOffset = -1, uListCount = -1, uTileSize = -1, uTileCountX = -1;

        public:
            Common() = default;
            ~Common() override;

            bool Prepare(int w, int h) override;
            std::vector<uint8_t> Pixels() override;
            const Stats& LastStats() const override { return stats; }
            const std::string& Error() const override { return error; }

        protected:
            // The one thing each renderer does differently.
            virtual void Submit(const Scene& scene) = 0;

            // The fragment shader source, without the shared prelude - Common
            // prepends kPrelude, so every renderer shades with the same maths.
            virtual const char* Fragment() = 0;

            // Colour attachments. 1 for the forward paths; Deferred overrides to
            // 4 for its G-buffer.
            virtual int ColourCount() { return 1; }

            // Whether the G-buffer attachments need float. RGBA8 clamps to 0..1,
            // which destroys normals (-1..1) and world positions, so any renderer
            // storing those overrides this to true.
            virtual bool FloatColour() { return false; }

        public:
            void Render(const Scene& scene, float dt) override;
    };

}
