
// ---------------------------------------------------------------------------
// Test/OPFR/main.cpp - the OPFR benchmark harness.
// ---------------------------------------------------------------------------
// WHAT IT DOES, in order:
//   1. Opens one window and one GL context.
//   2. For each renderer x each scene: Prepare, warm up, then time N frames with
//      GPU queries and report percentiles.
//   3. Compares each renderer's image against Forward's, so a speed win that is
//      actually a dropped light or a missing object shows up.
//
// WHY ONE CONTEXT FOR EVERYTHING:
// every renderer must run on the same GPU in the same process, or the numbers
// are not comparable. One context, renderers created and destroyed in turn.
//
// WHY PIXEL COMPARISON IS PART OF THE RUN, not a separate step:
// a renderer that is 30% faster because it draws half the scene is worthless.
// The harness compares images every run so that cannot pass unnoticed.
//
// USAGE: ./bin/OPFRTest [scene] [objects] [frames]
//   scene   1-7 (the spec's S1-S7), default 1
//   objects object budget, default 2000
//   frames  timed frames per renderer, default 60

#include "Common.hpp"
#include "Renderer.hpp"

#include <SDL3/SDL.h>
#include <glad/glad.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

// Everything the harness drives lives in Prime::OPFR. A using-directive here
// keeps the body readable: main() is about the run order, not namespaces.
using namespace Prime::OPFR;

namespace {

    constexpr int kWidth = 1280;
    constexpr int kHeight = 720;
    constexpr int kWarmup = 10;

    struct Timing {
        double meanMs = 0;
        double p1 = 0;      // 1% low, in ms - the stutter figure
        uint64_t gpuNs = 0;
    };

    // Counts pixels that differ between two images, and how far off they are.
    // A renderer is "visually equivalent" only if this is near zero.
    void Compare(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b,
                 const char* nameA, const char* nameB,
                 uint32_t& differing, double& meanDelta) {
        differing = 0;
        meanDelta = 0;
        size_t n = std::min(a.size(), b.size()) / 4;
        double sum = 0;
        for (size_t i = 0; i < n; i++) {
            int d = 0;
            for (int c = 0; c < 3; c++) d = std::max(d, std::abs((int)a[i * 4 + c] - (int)b[i * 4 + c]));
            if (d > 2) { differing++; sum += d; }
        }
        meanDelta = differing ? sum / differing : 0;
        (void)nameA; (void)nameB;
    }

    int LitPixels(const std::vector<uint8_t>& px) {
        int lit = 0;
        for (size_t i = 0; i < px.size() / 4; i++) {
            if (px[i * 4] > 8 || px[i * 4 + 1] > 8 || px[i * 4 + 2] > 8) lit++;
        }
        return lit;
    }
}

int main(int argc, char** argv) {
    int sceneKind = argc > 1 ? atoi(argv[1]) : 1;
    int budget = argc > 2 ? atoi(argv[2]) : 2000;
    int frames = argc > 3 ? atoi(argv[3]) : 60;

    if (sceneKind < 1 || sceneKind > 7) { printf("scene must be 1-7\n"); return 1; }
    if (budget < 1) budget = 1;
    if (frames < 1) frames = 1;

    if (!SDL_Init(SDL_INIT_VIDEO)) { printf("SDL init failed: %s\n", SDL_GetError()); return 1; }

    // 4.6 core explicitly. Panes does not ask for a version, but the harness
    // needs compute, indirect-count draws and MRT, so it asks.
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 6);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);

    SDL_Window* window = SDL_CreateWindow("OPFR Benchmark", kWidth, kHeight, SDL_WINDOW_OPENGL);
    if (!window) { printf("window failed: %s\n", SDL_GetError()); return 1; }

    SDL_GLContext context = SDL_GL_CreateContext(window);
    if (!context) { printf("context failed: %s\n", SDL_GetError()); return 1; }

    if (!gladLoadGLLoader((GLADloadproc)+[](const char* n) -> void* {
            return (void*)SDL_GL_GetProcAddress(n);
        })) { printf("glad failed\n"); return 1; }

    printf("GL %s on %s\n", glGetString(GL_VERSION), glGetString(GL_RENDERER));

    // vsync off: a 16.6ms floor would hide every difference below one frame.
    SDL_GL_SetSwapInterval(0);

    Scene scene = BuildScene((SceneKind)sceneKind, 12345u, budget);

    printf("\nscene S%d, %zu objects, %zu lights, %d frames\n",
           sceneKind, scene.objects.size(), scene.lights.size(), frames);

    struct Entry { const char* name; Renderer* (*make)(); };
    Entry entries[] = {
        { "Forward",    MakeForward },
        { "ForwardPlus", MakeForwardPlus },
        { "Deferred",   MakeDeferred },
        { "OPFR",       MakeOPFR },
    };

    std::vector<uint8_t> reference;
    std::string referenceName;

    // The 'batch' column is the spec's own kill gate: mean objects per batch must
    // stay above a third of the visible objects, or partitioning has stopped
    // paying for itself and OPFR is just overhead. Printing it means the gate is
    // checked on every run instead of needing a second tool.
    printf("\n%-14s %10s %10s %10s %8s %8s %7s %8s %7s\n",
           "renderer", "mean ms", "1% low", "gpu ms", "draws", "batches", "batch", "lights", "gate");

    for (const Entry& e : entries) {
        std::unique_ptr<Renderer> r(e.make());

        if (!r->Prepare(kWidth, kHeight)) {
            printf("%-14s FAILED: %s\n", e.name, r->Error().c_str());
            continue;
        }

        // REBUILD the scene for every renderer. On a static scene it makes no
        // difference, but S3 MOVES: without this the second renderer inherits
        // the scene wherever the first one's frames left it, so the two are
        // compared at different animation times and the pixel diff reports
        // drift instead of a bug (measured: S1 0 px, S3 30k px, same code).
        scene = BuildScene((SceneKind)sceneKind, 12345u, budget);

        // Warm-up frames: shader caches and driver state settle, and the first
        // frame of any renderer is always the slowest.
        for (int i = 0; i < kWarmup; i++) {
            // Animate BEFORE Render, so the moving scene actually moves. Without
            // this S3 renders the same static frame every time and its per-frame
            // partitioning cost never shows up - which is the whole point of S3.
            Animate(scene, 1.0f / 60.0f);
            r->Render(scene, 1.0f / 60.0f);
        }

        std::vector<double> samples;
        samples.reserve(frames);
        uint64_t totalGpuNs = 0;

        for (int i = 0; i < frames; i++) {
            // The timer brackets Render() only. Everything outside is harness
            // work and would be charged to the renderer otherwise. Animate is
            // outside for the same reason: it is scene maintenance, not the
            // renderer's work, and every renderer pays it identically.
            Animate(scene, 1.0f / 60.0f);

            Gpu::Timer timer = Gpu::MakeTimer();
            Gpu::Begin(timer);

            r->Render(scene, 1.0f / 60.0f);

            Gpu::End(timer);
            uint64_t ns = Gpu::Result(timer);
            Gpu::Destroy(timer);

            totalGpuNs += ns;
            samples.push_back((double)ns / 1e6);

            // Swap so the driver actually presents, matching a real frame.
            SDL_GL_SwapWindow(window);
        }

        double mean = 0;
        for (double s : samples) mean += s;
        mean /= (double)samples.size();

        // 1% low: the worst 1% of frames. Sorted descending, take the top 1%.
        std::vector<double> worst = samples;
        std::sort(worst.begin(), worst.end(), std::greater<double>());
        size_t lowCount = std::max<size_t>(1, worst.size() / 100);
        double p1 = 0;
        for (size_t i = 0; i < lowCount; i++) p1 += worst[i];
        p1 /= (double)lowCount;

        const Stats& s = r->LastStats();

        // The gate verdict, exactly as the spec words it: "if the mean batch
        // count exceeds roughly one third of the object count, the partitioning
        // benefit is unlikely". So the BATCH COUNT is compared against
        // objects/3 - not the mean batch size, which is what this first got
        // wrong. At 300 objects the threshold is 100 batches; OPFR's 11-41 is
        // well inside it. Renderers with no batches print "-": the gate is
        // OPFR's alone.
        const char* gate = "-";
        if (s.batches && s.visible) {
            gate = ((float)s.batches <= (float)s.visible / 3.0f) ? "pass" : "FAIL";
        }

        printf("%-14s %10.3f %10.3f %10.3f %8u %8u %7.1f %8.1f %7s\n",
               e.name, mean, p1, (double)totalGpuNs / 1e6 / (double)frames,
               s.drawCalls, s.batches, s.meanBatchSize, s.lightsPerPixel, gate);

        // Pixel check against the first renderer that produced an image.
        std::vector<uint8_t> px = r->Pixels();
        if (reference.empty()) {
            reference = px;
            referenceName = e.name;
            printf("  %-12s lit pixels %d (reference)\n", "", LitPixels(px));
        } else {
            uint32_t differing = 0;
            double delta = 0;
            Compare(reference, px, referenceName.c_str(), e.name, differing, delta);
            printf("  %-12s lit pixels %d, differs from %s: %u px (mean %0.1f)\n",
                   "", LitPixels(px), referenceName.c_str(), differing, delta);
        }

        GLenum err = Gpu::DrainErrors();
        if (err != GL_NO_ERROR) printf("  %-12s GL error: %s\n", "", Gpu::ErrorName(err));
    }

    SDL_GL_DestroyContext(context);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
