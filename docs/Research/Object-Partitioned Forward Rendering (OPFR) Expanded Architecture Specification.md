# Object-Partitioned Forward Rendering (OPFR): Expanded Architecture Specification

**Project:** Prime Engine | **Status:** Concept / Research | **Version:** 0.2 (expands 0.1) | **Targets:** C++26, Vulkan via NVIDIA NRI, SDL3

## 1. Purpose and Thesis

OPFR is a forward-rendering architecture built on two ideas that conventional pipelines do not combine:

1. **Object-partitioned rendering.** Visible objects are grouped into *batches of mutually non-overlapping objects* (in screen space), so objects inside a batch never contend for the same pixels.
2. **Centralized, geometry-aware lighting.** One global light store holds lights as *geometric shapes* (spheres, capsules, boxes, rectangles, meshes), not just point/spot/directional models, and is queried uniformly by every shading workload.

The goals from v0.1 stand: forward-style material flexibility, structured visibility, efficient batching, large light counts, and clean transparency. This version turns the concepts into concrete data structures, algorithms, pipeline stages, failure analysis, and a staged prototype plan.

### 1.1 Honest framing: what is and is not new

v0.1 asks that the design not merely rename an existing architecture. To honor that, this document states up front where OPFR overlaps with known techniques:

| OPFR element | Closest existing technique | Genuinely different? |
| --- | --- | --- |
| Screen-space grouping of non-overlapping objects | Tile/cluster binning; mobile TBDR binning; meshlet culling | Partly. Existing systems bin *by screen region*; OPFR bins *by object overlap relationships* |
| Depth-aware ordering | Front-to-back opaque sorting; depth pre-pass; Hi-Z occlusion culling | No, but it is a required supporting mechanism |
| Global light buffer | Forward+ / clustered light lists; deferred light accumulation | Partly. The buffer is standard; the *geometric light shapes* as first-class citizens are the distinctive part |
| Geometric lights | Area lights (LTC), emissive meshes, light volumes in deferred | Partly. Usually bolted on; here they are the core light model |
| Per-object preserved data (motion, depth, material refs) | Visibility buffers, G-buffers, object-ID buffers | Mostly no |

**Working conclusion:** the strongest candidate for a real distinction is the *combination* of an overlap-graph-driven batch structure with a unified geometric-light query system, where the batch structure also constrains which lights need evaluation per batch. The rest of this document is designed to test that claim, not assume it.

### 1.2 Key technical caveat

A GPU rasterizer already resolves overlap correctly through the depth test. Grouping non-overlapping objects therefore does **not** buy correctness; it must buy something else. Candidate benefits, each of which must be proven by measurement:

- **Order-independence within a batch**, enabling removal of strict submission ordering and better parallel submission (multiple secondary command buffers, or one multi-draw).
- **Depth-free or cheaper depth handling** for pixels covered by exactly one object in a batch (no read-modify-write contention, potentially no depth read).
- **Per-batch light sets**: the lights relevant to a batch's screen footprint can be culled once and shared by all objects in it.
- **Cache and ROP locality**: objects in a batch touch disjoint framebuffer regions.
- **A clean substrate for transparency**: non-overlapping batches combined with a separate ordered or order-independent path.

If none of these produce a measurable gain over clustered forward, the research outcome is a negative result, which is still valid and useful.

## 2. Terminology

- **Object:** a renderable instance: mesh reference, transform, material reference, flags.
- **Footprint:** the screen-space region an object may cover. Levels of precision: *AABB footprint* (cheapest), *tile-mask footprint* (bitmask over a coarse tile grid), *coverage footprint* (low-resolution raster of the object).
- **Conflict:** two objects whose footprints overlap.
- **Conflict graph:** nodes are objects, edges are conflicts.
- **Batch:** a set of objects with no mutual edges (an independent set), the result of graph coloring.
- **Layer:** an ordered sequence of batches. Batches are ordered by depth; objects within a batch are unordered.
- **Light shape:** a geometric volume or surface with an emission model.

## 3. Object-Partitioned Geometry

### 3.1 Storage model (resolving the v0.1 research requirement)

The v0.1 question was whether per-object data should be separate allocations, regions of shared allocations, or logical references. **Recommended default: logical structures referencing centralized storage.**

- One large **vertex/index arena** (suballocated, with a free-list or buddy allocator) holds all mesh data. Meshes are uploaded once and referenced by offset/size.
- A **per-object record table** (structure of arrays on the GPU) holds everything that varies per instance. Objects are *views* over shared mesh data.
- Separate physical per-object buffers are rejected as the default: Vulkan allocation counts and descriptor pressure scale poorly, and bindless access removes the usual reason to separate them.

Separate allocations remain a **benchmarked alternative** (Strategy C in section 13) in case locality gains outweigh the overhead.

### 3.2 Object record layout (SoA, GPU-resident)

| Field group | Contents | Notes |
| --- | --- | --- |
| Transform | Current and previous-frame world matrix (3x4 each) | Previous matrix drives motion vectors |
| Mesh ref | Arena offset, index count, meshlet range | Meshlets enable mesh-shader or compute culling |
| Material ref | Bindless material index | Resolved in the shading stage |
| Bounds | Local-space bounding sphere and AABB | Used for culling and footprint generation |
| Flags | Opaque / alpha-test / transparent, static / dynamic, shadow caster, emissive | Drives routing to pipeline paths |
| Footprint | Screen AABB, tile mask, min/max depth | Written each frame by compute |
| Partition | Batch index, layer index | Written by partitioning stage |

An **object-ID** is a stable 32-bit handle. Dynamic objects update their transform entries per frame through a persistently mapped staging ring, uploaded with a delta list so static objects cost nothing.

### 3.3 Per-object data preserved through the frame

To meet the v0.1 goal of retaining object-level information, the frame keeps:

- **Object ID** in a low-cost render target (needed for partition-aware post effects and debugging).
- **Motion vectors** computed from current vs previous transforms (and camera), written during forward shading.
- **Depth** in the standard depth attachment, plus a Hi-Z pyramid built after the opaque pass.

Material and normal data are **not** stored in a G-buffer; they are consumed in the forward pass. This is a deliberate difference from deferred.

## 4. Screen-Space Partitioning

### 4.1 Footprint generation (compute)

One thread per object:

1. Frustum-cull the bounding sphere.
2. Project the 8 AABB corners (or the oriented bounds) to clip space; clamp to the viewport.
3. Produce the screen AABB and conservative min/max NDC depth.
4. Optionally set bits in a **tile mask** (for example a 32x32 or 64x64 grid, 1 bit per tile, stored as multiple 64-bit words).
5. Test against the previous frame's Hi-Z for occlusion; mark occluded objects dead (two-phase occlusion culling is recommended to handle disocclusion).

Objects that cross the near plane produce unreliable AABBs and are flagged **large/unbounded** (section 4.4).

### 4.2 Conflict detection

Three precision tiers, chosen per scene by benchmark:

| Tier | Overlap test | Cost | Precision |
| --- | --- | --- | --- |
| 1: AABB | Rectangle intersection | O(n^2) naive; O(n log n) with a sweep line or spatial grid | Low: many false conflicts |
| 2: Tile mask | Bitwise AND of masks | Cheap per pair; broad phase reduces pairs | Medium |
| 3: Coverage raster | Rasterize low-res silhouettes into an ID/bit buffer; conflicts found where two IDs share a texel | Fixed cost relative to resolution | High, handles concave shapes |

**Broad phase:** assign each object to the tiles its AABB covers (a binning pass). Only objects sharing a tile are candidate pairs, which avoids O(n^2) cost in practice. This is the same data structure tiled lighting builds, so it can be shared.

**Tier 3 detail:** render each object's conservative silhouette into a small target (for example 1/8 resolution) where each texel stores a bitset or a small list of IDs via atomic operations. Texels containing 2+ IDs generate edges. This is the "more precise visibility system" mentioned in v0.1.

### 4.3 Batch assignment (graph coloring)

Optimal coloring is NP-hard, so use a heuristic suited to GPU or CPU execution:

- **Greedy first-fit by depth order:** sort objects front-to-back (or back-to-front), then assign each to the lowest batch index not used by any conflicting neighbor. Produces depth-consistent layers naturally.
- **Parallel variant (Jones-Plassmann style):** assign random priorities; in each round, vertices that are local maxima among uncolored neighbors take the next color. Good for GPU compute; needs several dispatches.
- **Bitmask first-fit:** with tile masks, maintain a per-batch union mask. An object joins the first batch whose union mask does not intersect its own, then ORs itself in. Order-dependent, but extremely cheap and a strong baseline.

**Recommendation:** start with bitmask first-fit on a depth-sorted list. It is simple, deterministic, and yields the depth-aware layering the spec wants. Move to graph coloring only if batch counts are too high.

**Expected batch count:** bounded below by the maximum number of objects stacked at any pixel (the depth complexity) and above by the maximum degree plus one. Scenes with high depth complexity produce many batches and therefore little benefit; this is the key scaling risk.

### 4.4 Special cases

- **Large objects** (terrain, skyboxes, walls spanning the screen) conflict with almost everything. They are placed in a dedicated **background layer** rendered first, outside the partitioning scheme.
- **Small objects at scale** (foliage, debris): handle by clustering many small instances into a *super-object* with a merged footprint, or by routing them to a standard instanced draw path that bypasses partitioning.
- **Dynamic objects:** recompute footprints every frame (cheap). Reuse the previous frame's batch assignment as the greedy seed to improve temporal stability and reduce batch thrash.
- **Camera motion:** partitioning is recomputed per frame; temporal reuse is an optimization, not a requirement.
- **Intersecting geometry:** footprints overlap, so the objects are placed in different batches or the same batch is disallowed; depth testing resolves the actual intersection.

## 5. Depth-Aware Ordering

### 5.1 Opaque

- Batches within the opaque set are sorted **front-to-back** by minimum depth so early-Z rejects later work. v0.1 notes back-to-front is possible; for opaque geometry it is generally inferior for overdraw and is retained only as a comparison mode.
- Optional **depth pre-pass** for batches flagged expensive to shade. Because batches are non-overlapping, a pre-pass over a batch may be unnecessary for itself, but it can still help downstream batches.
- After the opaque pass, build a **Hi-Z pyramid** for next-frame and second-phase occlusion culling.

### 5.2 Alpha-tested

Rendered after opaque with depth write enabled. Footprints are treated conservatively as opaque for partitioning.

### 5.3 Transparent

Transparent objects are **excluded from opaque partitioning** (consistent with v0.1's warning). They run in their own path (section 9).

## 6. Global Lighting System

### 6.1 Light store

A single GPU buffer, `LightStore`, structured as:

- **Light header table:** type, flags, shape index, color, intensity (photometric units), falloff model, shadow handle, influence bounds (sphere + AABB), world transform.
- **Shape payload buffer:** per-type parameters (radius, capsule endpoints and radius, box half-extents, rectangle size and two-sided flag, mesh reference and surface-area CDF for sampling).
- **Shadow table:** shadow map atlas rects, cascade data, or ray-traced shadow flags.
- **Light index lists:** the output of assignment (section 6.3).

Lights are added, removed, and updated through a delta buffer; removed slots are recycled via a free list. Capacity is limited by memory, not by a hardcoded cap, but the assignment stage has a per-cell list budget (section 6.3).

### 6.2 Geometric light shapes and evaluation

Each shape needs (a) an **influence bound** for culling and (b) an **evaluation model** for shading.

| Shape | Culling bound | Shading model |
| --- | --- | --- |
| Sphere | Sphere of radius plus falloff range | Analytic sphere-light approximation (representative point) |
| Capsule / tube | Capsule expanded by range | Closest-point on segment, with energy normalization |
| Rectangle / disk | Oriented box | **Linearly Transformed Cosines (LTC)** for analytic polygonal area lighting |
| Box volume | Box expanded by range | Treated as six rectangular emitters, or as a volumetric/ambient term |
| Emissive mesh | Mesh bounds expanded | Approximated by a set of proxy rectangles/spheres, or importance-sampled triangles for a budgeted sample count |
| Procedural volume | User-defined bound | User-provided shader callback (limited, see below) |

**Design principle:** exact analytic evaluation exists only for a few shapes. For arbitrary meshes, OPFR specifies a **proxy hierarchy**: the artist or an offline tool decomposes the emitter into analytic primitives or samples. This keeps evaluation bounded and avoids the unbounded cost of true arbitrary-mesh light integration.

**Shadows:** geometric lights imply soft, shape-dependent shadows. Options, in increasing cost: shadow-map atlas with PCSS-style filtering; multiple shadow samples distributed across the light shape; ray-traced shadows where hardware allows. Shadowing is the dominant cost for large area lights and must be budgeted per light.

**Procedural volumes:** arbitrary user shader code per light inside a tiled/clustered loop causes divergence and unpredictable cost. The spec permits a small fixed set of **built-in procedural kinds** rather than free-form shaders, to preserve predictable performance.

### 6.3 Light assignment

Light-to-region assignment is a compute stage producing per-cell light lists. Candidate structures, to be benchmarked:

1. **Clustered (3D froxels)**: screen tiles subdivided by depth slices. Best general-purpose baseline and handles depth discontinuities.
2. **Tiled (2D with per-tile min/max depth)**: cheaper, weaker with depth variance.
3. **Per-batch light sets (OPFR-specific):** for each batch, intersect the union footprint and depth range with light influence bounds to produce a compact list shared by all objects in that batch. Likely coarser than clustering but very cheap.
4. **Hybrid:** per-batch coarse list feeding a cluster-level refinement inside the fragment shader.

Geometric lights are tested against cells with their true influence bounds (sphere, capsule, OBB), not just spheres, which reduces false positives for elongated lights.

**Overflow policy:** each cell has a fixed capacity. When exceeded, the system either spills into an overflow list (counted and reported in debug builds), or drops the lowest-contribution lights using a contribution estimate. Silent dropping is not acceptable; the behavior must be selectable and visible.

**Meeting the "no arbitrary light cap" goal:** limits become memory and per-pixel cost limits rather than API limits. Predictable performance is protected by a configurable per-pixel evaluation budget and a debug heatmap of lights per cell.

## 7. Frame Pipeline (Detailed)

All stages target Vulkan through NRI. "Compute" means a compute dispatch, "Raster" a graphics pass.

| # | Stage | Type | Inputs | Outputs |
| --- | --- | --- | --- | --- |
| 1 | Scene collection and upload | CPU | Scene graph, change list | Updated object and light tables |
| 2 | Culling and footprints | Compute | Object table, previous Hi-Z | Visible list, footprints |
| 3 | Conflict detection | Compute | Footprints | Conflict structure (mask or graph) |
| 4 | Partitioning | Compute (or CPU) | Conflict structure, depth order | Batch and layer indices, indirect draw args |
| 5 | Light culling and assignment | Compute | Light store, footprints, depth | Per-cell and per-batch light lists |
| 6 | Shadow rendering | Raster | Light store, caster lists | Shadow atlas |
| 7 | Background and large-object layer | Raster | Large objects | Color and depth |
| 8 | Opaque batch rendering | Raster | Batch draw lists, light lists | Color, depth, motion, object ID |
| 9 | Hi-Z build and second-phase culling | Compute | Depth | Hi-Z, late visible list |
| 10 | Alpha-tested batches | Raster | Alpha-test batches | Color, depth |
| 11 | Transparency | Raster | Transparent objects | Color accumulation |
| 12 | Post-processing | Compute/Raster | Color, motion, depth | Final image |

**Ordering note vs v0.1:** v0.1 placed Global Lighting Preparation after partitioning; the expanded pipeline keeps that dependency (stage 5 uses footprints from stage 2), but shadow rendering can overlap with stages 3 to 4 using async compute or graphics queue overlap.

### 7.1 Draw submission

- **Preferred:** `vkCmdDrawIndexedIndirectCount` with a GPU-built draw list per batch, using bindless materials. CPU cost is near constant regardless of object count.
- **Alternative:** mesh shaders over meshlets, which fit the batch structure well because culling and footprint work happens at meshlet granularity.
- **Fallback:** CPU-built secondary command buffers per batch, recorded in parallel.

Barriers are required between batches only if batches share writable resources; since non-overlapping objects write disjoint pixels, **no inter-batch barrier is needed on the color attachment within a batch**, but the render pass still sees ordered batches across layers. Whether Vulkan implementations exploit this disjointness is hardware-dependent and must be measured, not assumed.

### 7.2 Shading

The forward fragment shader reads the material through a bindless index, evaluates PBR, and loops over the light list for its cell (or batch). Geometric light shapes are evaluated per section 6.2. Motion vectors and object ID are written as additional attachments (MRT). This stage is where OPFR must show that its light lists are *at least as tight* as clustered forward's.

## 8. Post-Processing

- **Tone mapping, bloom:** standard, operating on the HDR color target.
- **Motion blur:** uses the per-object motion vectors; object ID allows masking to avoid bleeding across object boundaries (per-object blur).
- **Temporal AA / upscaling:** uses motion vectors, depth, and jittered projection; partitioning must be computed against the *unjittered* projection to avoid per-frame instability.
- Other image-space effects (SSAO, SSR) consume depth and normals; since there is no G-buffer, a **thin normal+roughness target** can be written in the opaque pass if these effects are enabled, as an explicit opt-in cost.

## 9. Transparency

Transparency is routed away from the partitioned pipeline. Supported modes, selectable per material or per scene:

| Mode | Description | Best for | Weakness |
| --- | --- | --- | --- |
| Sorted | CPU/GPU depth sort of objects, per-object back-to-front | Few large transparent objects | Intersecting and self-overlapping geometry |
| Weighted blended OIT | Single pass accumulation and revealage | Many particles, glass | Approximate; weight tuning |
| Per-pixel linked list | Exact per-pixel lists, resolve pass | Complex stacks of glass | Memory and bandwidth |
| Depth peeling / dual peeling | N passes for N layers | Small layer counts | Multiple geometry passes |
| Hybrid | Sorted for large surfaces, WBOIT for particles | Production default candidate | Complexity |

**Partitioning role in transparency:** non-overlapping transparent objects can be drawn in any order within a batch, so the transparent set can also use batching, with batches sorted back-to-front. This is an extension that gives sorted transparency fewer ordering constraints. It does not remove the need for sorting between batches or for handling single-object self-overlap.

Light lists for transparent surfaces use the same clustered structure, since per-batch lists assume opaque depth ranges.

## 10. Known Weaknesses and Failure Cases

These are expected problems the prototype must confront early.

1. **High depth complexity** (forests, crowds, particle-heavy scenes): batch count approaches object count and the batching advantage disappears.
2. **Conservative footprints:** AABBs overestimate overlap. Long thin or diagonal objects create false conflicts. Tier 3 mitigates at extra cost.
3. **Partitioning cost:** if partitioning takes longer than the draw time it saves, the design fails. This is the main viability test.
4. **Temporal instability:** batch assignment can change frame to frame, causing performance variation (not visual change, since depth testing guarantees correctness).
5. **Large screen-covering objects:** handled by special layer, but this removes them from the benefits.
6. **Geometric light shadows:** high cost and complexity; the light model is only as good as its shadow solution.
7. **Light overflow:** cells with many large area lights can exceed budgets.
8. **Driver behavior:** GPUs process draws in submission order through the ROPs; "non-overlapping" does not automatically make hardware parallel. The gain may be smaller than the model predicts.
9. **Tile-based GPUs:** mobile TBDR hardware already bins by tile; OPFR may add nothing there. (Prime's target is desktop Vulkan, so this is lower priority.)
10. **Complexity cost:** more stages, more buffers, more debugging surface than clustered forward.

## 11. Memory and Bandwidth Model

Estimates to be validated, using N objects, L lights, a tile grid of T tiles, and Z depth slices:

- **Object table:** roughly 200 to 300 bytes per object (transforms, flags, footprint, partition). For 100k objects, about 20 to 30 MB.
- **Tile masks:** T bits per object. A 60x34 tile grid is about 2040 bits (about 256 bytes) per object, so tile masks cost more than the rest of the object data. Mitigation: store masks only for objects that survive culling, and use sparse or hierarchical masks.
- **Light store:** about 64 to 128 bytes per light plus shape payload.
- **Cluster lists:** T x Z cells x (list capacity x 4 bytes). For 60x34x24 cells and a capacity of 64, about 12.5 MB.
- **Shadow atlas:** typically the largest consumer; independent of architecture.

The design must report these numbers per frame in a debug overlay so memory claims are checked against reality.

## 12. Benchmarking Plan

### 12.1 Baselines

Implement each in the same engine, with shared material and light code where possible, to keep comparisons fair: conventional forward, Forward+ (tiled), clustered forward, and deferred. A depth pre-pass variant of each is also measured.

### 12.2 Scenes

| ID | Scene | What it tests |
| --- | --- | --- |
| S1 | Grid of thousands of small, separated objects | Best case for partitioning |
| S2 | Dense overlapping props | Worst case for partitioning |
| S3 | Many moving objects | Per-frame partitioning cost |
| S4 | Thousands of sphere/capsule/rect lights | Light store and assignment |
| S5 | Heavy transparency (glass, particles) | Transparency paths |
| S6 | Large occluded environment (interior, city) | Culling and Hi-Z |
| S7 | Mixed realistic game scene | Overall viability |

### 12.3 Metrics

GPU frame time and per-stage timings (via timestamp queries), CPU frame time, partitioning time, batch count and mean batch size, draw-call count, overdraw (via counters or debug visualization), memory usage, bandwidth (via vendor profilers), lights evaluated per pixel, and frame-time variance (stutter).

### 12.4 Methodology

- Fixed resolutions (1080p, 1440p, 4K), fixed camera paths, warm-up frames, many-frame averages with percentile reporting (1% and 0.1% lows).
- Test on at least two GPU vendors. Use vendor tools (Nsight, RGP) to confirm *why* a result occurs.
- Visual equivalence check: image diff against a reference render to ensure no technique silently drops lights or quality.
- **Success criteria (suggested):** OPFR must beat clustered forward by a meaningful margin (for example 10% or more GPU frame time) on at least two representative scenes without regressing others by more than 5%, or demonstrate a qualitative capability (geometric lights at scale) not practical in baselines.

## 13. Implementation Strategies

Three strategies are proposed so the project can pick or hybridize.

**Strategy A: Minimal (lighting-first).** Implement the global light store and geometric lights inside a clustered forward renderer. No partitioning. This isolates the lighting contribution and gives a usable system even if partitioning fails. **Lowest risk.**

**Strategy B: Full OPFR (GPU-driven).** Compute-based footprints, tile-mask conflict detection, bitmask first-fit partitioning, indirect multi-draw per batch, per-batch light sets feeding clustered refinement. **Highest potential, highest risk.**

**Strategy C: Physically separated object buffers.** Variation of B with per-object or per-group allocations to test locality. Only pursued if B shows memory-locality sensitivity.

Recommendation: build A first, then layer B on top, so every added component is measurable against the previous.

## 14. Prototype Roadmap

| Phase | Deliverable | Exit criterion |
| --- | --- | --- |
| P0 | Engine groundwork: NRI frame graph, bindless materials, GPU timing, debug overlay | Stable baseline forward renderer with per-stage timing |
| P1 | Baselines: forward, clustered forward, deferred | Verified visual parity, recorded benchmarks |
| P2 | Global light store with sphere, capsule, rectangle lights (LTC) | Visual correctness, scales to thousands of lights |
| P3 | Footprint generation, tile-mask conflict detection, CPU reference partitioner | Visualization of conflicts and batches; batch counts on S1 to S7 |
| P4 | GPU partitioning and indirect draw per batch | Partitioning time under budget (target: under 10% of frame time) |
| P5 | Per-batch light sets and cluster hybrid | Light list tightness compared to clustered |
| P6 | Transparency modes and post-processing | All scenes render correctly |
| P7 | Full benchmark campaign and write-up | Go/no-go decision against success criteria |

**Early kill gate (end of P3):** gather batch counts and partitioning cost on S1 to S7. If the mean batch count exceeds roughly one third of the object count on realistic scenes, the partitioning benefit is unlikely and the project should refocus on Strategy A.

## 15. Engine Integration (Prime)

- **Language:** C++26. Use `std::span`, `constexpr`-heavy descriptor definitions, and strongly typed handles for objects, lights, and batches. Keep GPU-visible structs standard-layout with explicit padding and shared definitions between C++ and shader code.
- **API:** Vulkan through NRI. Required features to verify: descriptor indexing/bindless, indirect draw count, timestamp queries, and optionally mesh shaders and ray queries. Capability checks should gate optional paths.
- **SDL3:** window and swapchain only; no rendering logic depends on it.
- **Shaders:** a single shader source language (HLSL or GLSL via a consistent toolchain) with shared headers for the light store and object table layouts.
- **Dependencies:** none beyond NRI and SDL3 for the core; any profiling or debug UI is optional and isolated.
- **Debug tooling (required, not optional):** batch visualization (color by batch), conflict graph overlay, per-cell light-count heatmap, footprint boxes, and per-stage timing graphs. A partition-based renderer is nearly impossible to tune without these.

## 16. Open Questions (Prioritized)

1. How much does partitioning actually reduce GPU time on current desktop hardware, given in-order ROP behavior?
2. What is the lowest-cost footprint precision (tier 1, 2, or 3) that yields acceptable batch counts?
3. Can per-batch light sets be tight enough to replace cluster lists, or are they only a coarse pre-filter?
4. What shadow strategy makes geometric lights practical at scale?
5. How should emissive meshes be decomposed into proxies, offline or at runtime?
6. Does partition-aware ordering improve transparency enough to justify the added complexity?
7. Can partitioning be made temporally coherent to reduce per-frame recomputation?
8. Is there a hybrid in which only the lighting system is adopted and partitioning is applied selectively (for example only to complex materials)?

## 17. Summary of Changes from v0.1

- Resolved the object-buffer storage question with a recommended default and an alternative to benchmark.
- Specified footprint generation, three conflict-detection tiers, and concrete batch-assignment algorithms.
- Defined a light-store layout, shape-by-shape culling and shading models, and assignment strategies including the OPFR-specific per-batch light set.
- Expanded the pipeline into 12 concrete stages with inputs and outputs.
- Added failure-case analysis, a memory model, a detailed benchmark plan with success criteria, three implementation strategies, a phased roadmap with a kill gate, and Prime integration notes.
- Added an explicit comparison to existing techniques to address the requirement that OPFR not be a renamed architecture.

*The fundamental concepts, object-partitioned rendering and centralized geometric lighting, are preserved. All performance claims remain hypotheses until measured.*
