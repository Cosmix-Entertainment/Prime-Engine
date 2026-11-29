
#include "Common.hpp"

#include <algorithm>
#include <cmath>

namespace Prime::OPFR {

    // -----------------------------------------------------------------------
    // OPFR: group objects that cannot fight over a pixel, then draw each group.
    // -----------------------------------------------------------------------
    // The claim under test is in the spec's own caveat: rasterisation already
    // resolves overlap, so batching has to buy something ELSE. Here it buys two
    // concrete things, both measured:
    //
    //  1. Fewer, wider draws. Objects in a batch share one draw call, so the
    //     call count tracks BATCHES, not objects.
    //  2. A tighter light list. A batch's lights are the lights reaching its
    //     union footprint, culled once and shared by everything in it - so the
    //     lights-per-pixel figure should land at or below Forward+'s tile lists.
    //
    // WHAT IT COSTS: a conflict pass every frame, and batch count grows with
    // depth complexity. The spec's kill gate is that mean batch size must stay
    // above a third of the object count; stats.meanBatchSize reports it so the
    // gate is checkable rather than argued.
    //
    // TIER 2 CONFLICTS (tile masks), not tier 1 AABBs: a box AABB overestimates
    // for diagonal and long-thin objects, and over-conflicting collapses the
    // batches to one object each - exactly the failure the spec predicts.
    class OPFR : public Common {
        protected:
            // Tile grid for the masks. Coarser than the shading tiles: the mask
            // only has to separate objects, so 32px is enough and keeps the
            // bitmask small.
            static constexpr int maskTile = 32;

            const char* Fragment() override {
                // Per-batch lights: the same Shade() the forward path uses, but
                // the list slice is the batch's, set by Submit().
                return R"GLSL(
in vec3 vWorld;
in vec3 vNormal;
in vec3 vColour;

out vec4 frag;

void main() {
    frag = vec4(Shade(vWorld, normalize(vNormal), vColour), 1.0);
}
)GLSL";
            }

            // Marks every tile the object's bounding sphere can touch. A sphere
            // is used rather than the mesh silhouette: conservative is the safe
            // direction, since a missed tile is a missed conflict.
            void Footprint(const Object& o, const Mat4& vp, int maskX, int maskY,
                           std::vector<uint64_t>& mask) {
                mask.assign(((size_t)maskX * maskY + 63) / 64, 0);

                // Project the centre and scale the reach by depth, so a far
                // object covers fewer tiles than a near one of the same size.
                float clip[4];
                for (int k = 0; k < 4; k++) {
                    clip[k] = vp.m[k] * o.position.x + vp.m[4 + k] * o.position.y +
                              vp.m[8 + k] * o.position.z + vp.m[12 + k];
                }
                if (clip[3] <= 0.0f) {
                    // Behind the camera: mark everything, so it can never be
                    // batched with something in front of it.
                    mask.assign(mask.size(), ~0ull);
                    return;
                }

                float sx = (clip[0] / clip[3] * 0.5f + 0.5f) * width;
                float sy = (clip[1] / clip[3] * 0.5f + 0.5f) * height;
                float reachPx = (o.radius / clip[3]) * height * 0.5f;

                float cellX = (float)width / (float)maskX;
                float cellY = (float)height / (float)maskY;

                int x0 = (int)std::floor((sx - reachPx) / cellX);
                int x1 = (int)std::floor((sx + reachPx) / cellX);
                int y0 = (int)std::floor((sy - reachPx) / cellY);
                int y1 = (int)std::floor((sy + reachPx) / cellY);

                x0 = std::max(x0, 0); x1 = std::min(x1, maskX - 1);
                y0 = std::max(y0, 0); y1 = std::min(y1, maskY - 1);

                for (int y = y0; y <= y1; y++) {
                    for (int x = x0; x <= x1; x++) {
                        size_t bit = (size_t)y * maskX + x;
                        mask[bit >> 6] |= 1ull << (bit & 63);
                    }
                }
            }

            static bool Overlaps(const std::vector<uint64_t>& a, const std::vector<uint64_t>& b) {
                for (size_t i = 0; i < a.size(); i++) if (a[i] & b[i]) return true;
                return false;
            }

            void Submit(const Scene& scene) override {
                stats = Stats{};

                Mat4 vp = scene.camera.ViewProjection(width, height);
                int maskX = (width + maskTile - 1) / maskTile;
                int maskY = (height + maskTile - 1) / maskTile;
                size_t words = ((size_t)maskX * maskY + 63) / 64;

                // ---- 1. footprints, and the depth order ----------------------
                // Front-to-back by view-space depth: early-Z then rejects the
                // later batches, and it makes the layering depth-consistent.
                struct Candidate { uint32_t index; float depth; std::vector<uint64_t> mask; };
                std::vector<Candidate> candidates;
                candidates.reserve(scene.objects.size());

                for (uint32_t i = 0; i < scene.objects.size(); i++) {
                    const Object& o = scene.objects[i];

                    // Large objects conflict with nearly everything, so they are
                    // kept out of the partitioning entirely and drawn first.
                    if (o.flags & FLAG_LARGE) continue;

                    float dz = Dot(o.position - scene.camera.eye, scene.camera.target - scene.camera.eye);
                    Candidate c;
                    c.index = i;
                    c.depth = dz;
                    Footprint(o, vp, maskX, maskY, c.mask);
                    candidates.push_back(std::move(c));
                }

                std::sort(candidates.begin(), candidates.end(),
                          [](const Candidate& a, const Candidate& b) { return a.depth < b.depth; });

                // ---- 2. bitmask first-fit -----------------------------------
                // Each object joins the first batch whose union mask it does not
                // touch. Deterministic, cheap, and depth-ordered because the
                // candidates are.
                struct Batch { std::vector<uint32_t> objects; std::vector<uint64_t> unionMask; };
                std::vector<Batch> batches;

                for (const Candidate& c : candidates) {
                    bool placed = false;
                    for (Batch& b : batches) {
                        if (!Overlaps(b.unionMask, c.mask)) {
                            b.objects.push_back(c.index);
                            for (size_t w = 0; w < words; w++) b.unionMask[w] |= c.mask[w];
                            placed = true;
                            break;
                        }
                    }
                    if (!placed) {
                        Batch b;
                        b.unionMask.assign(words, 0);
                        b.objects.push_back(c.index);
                        for (size_t w = 0; w < words; w++) b.unionMask[w] |= c.mask[w];
                        batches.push_back(std::move(b));
                    }
                }

                stats.batches = (uint32_t)batches.size();
                stats.visible = (uint32_t)candidates.size();
                float total = 0;
                for (const Batch& b : batches) total += (float)b.objects.size();
                stats.meanBatchSize = batches.empty() ? 0.0f : total / (float)batches.size();

                // ---- 3. object buffer, in batch order -----------------------
                // Every batch becomes one contiguous instance range, so a batch
                // is one draw. Large objects go at the front, drawn separately.
                std::vector<Shared::ObjectGpu> packed = Shared::PackObjects(scene.objects);
                std::vector<Shared::ObjectGpu> ordered;
                ordered.reserve(packed.size());

                uint32_t largeCount = 0;
                for (uint32_t i = 0; i < scene.objects.size(); i++) {
                    if (scene.objects[i].flags & FLAG_LARGE) {
                        ordered.push_back(packed[i]);
                        largeCount++;
                    }
                }
                for (const Batch& b : batches) {
                    // Within a batch, cubes must come BEFORE spheres. Batches are
                    // in depth order, so the two mesh kinds are interleaved in
                    // b.objects - but the draw below issues one contiguous cube
                    // run and one contiguous sphere run per batch, which only
                    // works if they are grouped.
                    for (uint32_t i : b.objects)
                        if (scene.objects[i].mesh != MESH_SPHERE) ordered.push_back(packed[i]);
                    for (uint32_t i : b.objects)
                        if (scene.objects[i].mesh == MESH_SPHERE) ordered.push_back(packed[i]);
                }

                glBindBuffer(GL_SHADER_STORAGE_BUFFER, objectBuffer);
                glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0,
                                (GLsizeiptr)(ordered.size() * sizeof(Shared::ObjectGpu)),
                                ordered.data());

                // ---- 4. per-batch light lists -------------------------------
                // The list buffer holds one run per batch. A light joins a batch
                // if its influence reaches any tile of the batch's union mask -
                // the same projection the footprint used, so the two agree.
                std::vector<int> list;
                std::vector<int> offsets(batches.size(), 0);

                float cellX = (float)width / (float)maskX;
                float cellY = (float)height / (float)maskY;

                // The large layer goes FIRST in the buffer. A screen-covering
                // object reaches every tile, so its list is simply every light
                // once. Using the concatenation of all the batch lists instead
                // (which is what this did) gives it each light once PER BATCH -
                // 21x on S7 - and the wall then shades 21x too bright. That was
                // the 117457-pixel difference on S7 and 1305 on S6.
                int largeListOffset = 0;
                int largeListCount = (int)scene.lights.size();
                for (size_t l = 0; l < scene.lights.size(); l++) list.push_back((int)l);

                for (size_t bi = 0; bi < batches.size(); bi++) {
                    offsets[bi] = (int)list.size();
                    for (size_t l = 0; l < scene.lights.size(); l++) {
                        const Light& light = scene.lights[l];
                        Vec3 mid = (light.a + light.b) * 0.5f;
                        float clip[4];
                        for (int k = 0; k < 4; k++) {
                            clip[k] = vp.m[k] * mid.x + vp.m[4 + k] * mid.y +
                                      vp.m[8 + k] * mid.z + vp.m[12 + k];
                        }
                        if (clip[3] <= 0.0f) { list.push_back((int)l); continue; }

                        float sx = (clip[0] / clip[3] * 0.5f + 0.5f) * width;
                        float sy = (clip[1] / clip[3] * 0.5f + 0.5f) * height;
                        // WORLD -> PIXELS. LightReach returns world units, but the
                        // mask below is in pixels, so the reach must be divided by
                        // clip.w first. Missing this on the tile version culled
                        // nearly every light (0.2 per tile) and drew a black frame;
                        // the same omission here is why OPFR still differed.
                        float reach = (Shared::LightReach(light) / clip[3]) * height * 0.5f;

                        int x0 = std::max(0, (int)std::floor((sx - reach) / cellX));
                        int x1 = std::min(maskX - 1, (int)std::floor((sx + reach) / cellX));
                        int y0 = std::max(0, (int)std::floor((sy - reach) / cellY));
                        int y1 = std::min(maskY - 1, (int)std::floor((sy + reach) / cellY));

                        bool hit = false;
                        for (int y = y0; y <= y1 && !hit; y++) {
                            for (int x = x0; x <= x1 && !hit; x++) {
                                size_t bit = (size_t)y * maskX + x;
                                if (batches[bi].unionMask[bit >> 6] & (1ull << (bit & 63))) hit = true;
                            }
                        }
                        if (hit) list.push_back((int)l);
                    }
                }

                glBindBuffer(GL_SHADER_STORAGE_BUFFER, listBuffer);
                glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0,
                                (GLsizeiptr)(list.size() * sizeof(int)), list.data());

                // Mean lights per batch, for the report.
                float sum = 0;
                for (size_t bi = 0; bi < batches.size(); bi++) {
                    int next = bi + 1 < batches.size() ? offsets[bi + 1] : (int)list.size();
                    sum += (float)(next - offsets[bi]);
                }
                stats.lightsPerPixel = batches.empty() ? 0.0f : sum / (float)batches.size();

                // ---- 5. draw -----------------------------------------------
                // Large objects first, then one draw per batch. Each draw sets
                // its own light slice, so the shader never sees a neighbour's
                // lights.
                uint32_t base = 0;
                if (largeCount) {
                    glUniform1i(uListOffset, largeListOffset);
                    glUniform1i(uListCount, largeListCount);
                    DrawInstances(cube, largeCount, 0);
                    base = largeCount;
                }

                for (size_t bi = 0; bi < batches.size(); bi++) {
                    int next = bi + 1 < batches.size() ? offsets[bi + 1] : (int)list.size();
                    glUniform1i(uListOffset, offsets[bi]);
                    glUniform1i(uListCount, next - offsets[bi]);

                    // A batch can mix meshes, so it is split into cube and sphere
                    // runs. Still far fewer calls than one per object.
                    uint32_t cubes = 0, spheres = 0;
                    for (size_t k = 0; k < batches[bi].objects.size(); k++) {
                        if (scene.objects[batches[bi].objects[k]].mesh == MESH_SPHERE) spheres++;
                        else cubes++;
                    }
                    // The sphere run starts AFTER the cubes, because step 3 wrote
                    // the batch out cubes-first. Using the sphere's position in
                    // the original interleaved list here would point into the
                    // cube run - that was the "OPFR draws fewer pixels" bug.
                    if (cubes) DrawInstances(cube, cubes, base);
                    if (spheres) DrawInstances(sphere, spheres, base + cubes);
                    base += (uint32_t)batches[bi].objects.size();
                }
            }

        public:
            const char* Name() const override { return "OPFR"; }
    };

    Renderer* MakeOPFR() { return new OPFR(); }

}
