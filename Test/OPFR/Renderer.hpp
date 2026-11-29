
#pragma once

// ---------------------------------------------------------------------------
// Renderer.hpp - the contract every renderer implements.
// ---------------------------------------------------------------------------
// WHY AN INTERFACE:
// the harness has to drive three renderers through the SAME sequence so the only
// difference between them is the submission strategy - which is the thing being
// measured. If each renderer had its own setup/frame/teardown shape, a timing
// difference could just as easily be the harness's fault.
//
// WHY Prepare() IS SEPARATE FROM Render():
// Prepare() builds pipelines, buffers and targets. It runs once and must be
// outside the timed region, because pipeline creation costs milliseconds and
// would swamp a frame measured in hundreds of microseconds.
//
// WHY Stats EXISTS:
// frame time alone does not say whether OPFR's partitioning actually produced
// anything. The spec's own kill gate is a batch-count threshold, so each renderer
// reports its own numbers and the harness compares them rather than guessing.

#include "Gpu.hpp"
#include "Scene.hpp"
#include "Shared.hpp"

#include <string>
#include <vector>

namespace Prime::OPFR {

    // What one frame of a renderer produced, for the report.
    struct Stats {
        // Draw calls actually issued. OPFR's whole claim is that this falls
        // toward one per batch; if it does not, the design did nothing.
        uint32_t drawCalls = 0;
        // Batches/layers OPFR produced. Zero for the non-partitioning renderers.
        uint32_t batches = 0;
        // Mean objects per batch, for the spec's kill gate.
        float meanBatchSize = 0.0f;
        // Lights evaluated per fragment on average, sampled at a few pixels.
        // The number that proves a light list is tight, not just present.
        float lightsPerPixel = 0.0f;
        // Objects that survived culling.
        uint32_t visible = 0;
    };

    struct Renderer {
        virtual ~Renderer() = default;

        virtual const char* Name() const = 0;

        // Builds everything that must not be inside the timed region.
        // Returns false with .error filled if a shader or target failed - a
        // renderer that silently renders black would corrupt the comparison.
        virtual bool Prepare(int width, int height) = 0;

        // Renders one frame into the internal colour target.
        virtual void Render(const Scene& scene, float dt) = 0;

        // Reads the final colour back for the image comparison.
        virtual std::vector<uint8_t> Pixels() = 0;

        virtual const Stats& LastStats() const = 0;
        virtual const std::string& Error() const = 0;
    };

    // Factories. One per strategy, so the harness can name them on the command
    // line and the renderers stay independent of each other.
    Renderer* MakeForward();        // conventional forward: every light per draw
    Renderer* MakeForwardPlus();    // tiled: light list per screen tile
    Renderer* MakeDeferred();       // G-buffer + fullscreen light accumulation
    Renderer* MakeOPFR();           // object-partitioned: batches + per-batch lights

}
