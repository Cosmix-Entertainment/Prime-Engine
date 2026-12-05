# Unified Hybrid Rendering System: Screen-Space Path Tracing, Radiance Cascades, Caustic Cascades & Sparse Voxel Scene

| | |
| :--- | :--- |
| **Target engine** | Raster Forward+ / Deferred hybrid (Vulkan 1.3 / D3D12) |
| **Host language** | C++20 |
| **Shading language** | Slang |
| **Status** | Design spec v3. Each major item carries a status tag (Section 1.4) |

> **At a glance.** Primary visibility stays raster. Indirect light and reflections start as screen-space path tracing (SSPT). When a path leaves the screen or cannot be resolved there, it continues in world space: sharp paths trace an exact ray through a backend-neutral interface (default backend: a variable-size sparse voxel scene), and everything else reads a single stack of **Radiance Cascades** (RC) that serves as both the diffuse GI and the specular reflection source. Off-screen hits are lit from three world-space pieces: surface attributes and cached lit radiance in the voxel scene, light sources in a world-space light tree of custom-shaped emitters, built for very large counts, and indirect light from the RC themselves (Section 6). Caustic Cascades remain a separate gather. There are no irradiance probes, no separate SSR, and no screen-space light data.

---

## 1. System Overview

### 1.1 Goals

- Improve reflections, GI, and caustics **without** requiring hardware ray tracing, planar reflection cameras, a separate SSR pass, or a second probe system.
- Keep rasterization for primary visibility. Rays exist only as secondary paths from surface points the raster pass already found.
- Work on compute-only GPUs (Pascal class). Hardware RT is an optional backend, not a requirement.
- Never hard-code the cascade logic to one scene representation (SDF, BVH, SVO, or RT).
- Scale to very large numbers of custom-shaped lights: shading cost follows the number of samples taken, not the number of emitters.

### 1.2 Components

| Component | Space | Holds | Used for |
| :--- | :--- | :--- | :--- |
| G-Buffer + previous-frame lit color and depth | Screen | Position, normal, roughness, metallic, albedo; last frame's lit color | Primary visibility; SSPT stage-1 hits |
| Radiance Cascades (RC) | World, camera-snapped clipmaps | Merged octahedral radiance + transmittance | Diffuse GI, glossy/rough specular, far-field continuation |
| Exact-ray tier | World rays from surface points | Nothing stored | Sharp mirrors, glass, water |
| Caustic Cascades | Gather function (+ optional froxel cache) | Computed irradiance $E(\mathbf{x})$ | Caustics, god rays |
| Sparse voxel scene (SVO) | World, variable leaf size | Surface attributes + cached diffuse radiance | Default trace backend; off-screen hit shading |
| World light tree | World, not tied to the camera | Hierarchy of emitter bounds, power, and orientation cones, plus per-shape point samplers | Importance-sampling custom-shaped emitters anywhere, on- or off-screen, at a cost that grows slowly with emitter count |
| Curvature data | Per mesh or volume | Mean curvature $\kappa$, surface flags | Cone widening, caustic focusing, caster search |

### 1.3 What changed from earlier drafts

| Earlier idea | Now |
| :--- | :--- |
| Global G-buffer holding light data | Split into SVO surface attributes, a world light tree, and cached lit radiance in the SVO (Section 6) |
| Irradiance probes | Diffuse view of the RC; no second probe set |
| Reflection Cascades as a separate stack | Specular view of the same RC; shared traces and storage |
| Separate SSR | Not needed; SSPT is the screen-space stage |
| Hi-Z screen trace as an optional extra | Replaced by SSPT stage 1 |

Existing code identifiers still use the old `ReflectionCascade*` names; rename them when convenient.

### 1.4 Status tags

- **[Validated]**: exercised by the WebGPU prototype (Section 15).
- **[Designed]**: from the original spec; not yet validated.
- **[Proposed]**: new in this revision; no prototype evidence. The off-screen lighting design (Section 6) is entirely in this category.

---

## 2. Path Flow

Every indirect path starts with a screen-space trace and falls back to world space only when it must.

```text
Surface point from the G-Buffer (position, normal, roughness, metallic)
  |
  v
STAGE 1: SSPT through the depth buffer
  |-- hits something on screen -------> radiance = previous-frame lit color at the hit
  |-- exits the screen / unresolved --> STAGE 2 from the exit point
                                          |
                                          |-- sharp lobe -----> exact world ray (tracing interface)
                                          |                      hit  -> hit radiance (Section 6)
                                          |                      miss -> RC far lookup, then sky
                                          |-- glossy / rough --> read RC along the path direction
```

**Exit conditions for stage 1:** the ray leaves the screen bounds; the ray passes behind a depth surface by more than the thickness tolerance, so depth alone cannot say what is there; or the step or distance cap is reached.

**Combining stages.** Stage 1 is the near segment of the path. If it hits, transmittance is 0 and the path ends. Otherwise the path continues with the same merge rule the cascades use:

$$L = L_{\text{screen}} + T_{\text{screen}} \cdot L_{\text{world}}$$

**Avoiding a seam at the screen edge.** Screen hits read lit color rendered by the raster lighting pass, while world hits read cached radiance. If the two disagree in brightness, a seam appears at the screen boundary and moves with the camera. Both must therefore use the same light model, BRDF, and shadow source (one shared hit-lighting function; see Section 14), and the screen result should fade into the world result near the border. This is a design intent and has not been tested.

---

## 3. Per-Frame Render Graph

1. **Raster: shadow maps, G-Buffer, Forward+ direct lighting** *(GPU)*. Produces the G-Buffer and the lit color buffer for visible surfaces. Tile-based Forward+ light lists are screen-space, so off-screen lights are not in them. This is why Section 6 adds a world light tree. Tile lists also cap how many lights a tile can hold, so with very large light counts, on-screen direct lighting needs the same sampler (Section 6.6).
2. **World updates** *(C++ host)*. Snap each RC clipmap origin to integer voxel increments (`floor(camPos / voxelSize) * voxelSize`) and mark newly scrolled slices dirty; apply SVO updates for changed geometry; upload dirty-mover volumes.
3. **World light tree build / refit** *(GPU)* **[Proposed]**. Builds or refits a hierarchy over all lights (not the screen tile lists). Static lights are built once; only changed lights are refit each frame.
4. **Demand-driven probe marking** (`MarkActiveProbes.slang`) *(GPU)* **[Designed]**.
5. **Active-probe compaction** *(GPU)* **[Designed]**. Produces `activeProbeList` and the indirect dispatch arguments. Not specified in this document.
6. **RC trace and top-down merge, C2 → C1 → C0** (`TraceAndMergeCascade.slang`) *(GPU)* **[Validated, in a different form]**. Rays go through the tracing interface. Hits are shaded with the hit-radiance function (Section 6.4), which reads the SVO cache and the previous frame's RC.
7. **SVO cache update, budgeted** *(GPU)* **[Proposed]**. Re-lights a limited number of voxels using lights sampled from the light tree and the freshly merged RC (Section 6.5).
8. **SSPT and world fallback** *(GPU)*. Stage 1 per pixel, then stage 2 as in Section 2, including exact rays for sharp paths.
9. **Caustics and media** *(GPU)* **[Validated]**. Caustic gather in surface lighting and, optionally, froxel injection for god rays.
10. **Resolve and denoise** *(GPU)*. Blend tiers by roughness, apply bilateral filtering with G-Buffer normals and depth, and perform temporal accumulation. The result becomes next frame's lit color buffer.

---

## 4. Radiance Cascades

### 4.1 Layout **[Designed]**

| Level | Probe grid ($X \times Y \times Z$) | Octahedral bins | Voxel size | Texture dimensions (`R16G16B16A16_FLOAT`) | Interval range $[t_{\min}, t_{\max}]$ | Clipmap span | VRAM (double-buffered) |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| **C0** | $64 \times 32 \times 64$ | $4 \times 4$ | $0.1875\text{ m}$ | $256 \times 128 \times 64$ | $0.0\text{ m} \to 1.5\text{ m}$ | $12 \times 6 \times 12\text{ m}$ | $32\text{ MB}$ |
| **C1** | $32 \times 16 \times 32$ | $8 \times 8$ | $1.125\text{ m}$ | $256 \times 128 \times 32$ | $1.5\text{ m} \to 6.0\text{ m}$ | $36 \times 18 \times 36\text{ m}$ | $16\text{ MB}$ |
| **C2** | $16 \times 8 \times 16$ | $16 \times 16$ | $7.5\text{ m}$ | $256 \times 128 \times 16$ | $6.0\text{ m} \to 32.0\text{ m}$ | $120 \times 60 \times 120\text{ m}$ | $8\text{ MB}$ |

**Total footprint: 56 MB.**

- **Texture dimensions:** probe grid X and Y times the octahedral bin count (each probe owns an `octDim × octDim` tile in XY); Z is the probe grid Z.
- **Clipmap span:** probe grid × voxel size. **VRAM:** texel count × 8 bytes × 2 (ping-pong).
- **Texel contents:** `RGB` = premultiplied interval radiance; `A` = interval transmittance $T \in [0, 1]$.
- **Interval overlap:** the trace shader extends each cascade's start distance backwards by `overlap × (tEnd − tStart)` (overlap = 0.18).
- **Angular resolution:** 16, 64, and 256 directions per probe give bins of about 50°, 25°, and 13°.
- **Merged storage:** each texel holds its own interval merged with everything above it. C0 therefore holds the full-sphere radiance seen from its probe (all distances), at low angular resolution.

### 4.2 Three ways to read the RC

**Diffuse view [Proposed].** Irradiance at a surface point is the cosine-weighted integral of C0's merged tile, using trilinear spatial interpolation with the G-Buffer plane-distance weights from `SampleToroidalCascade`. Octahedral texels do not subtend equal solid angle, so each texel needs a solid-angle weight. For efficiency, a per-probe reduction of the tile (for example a low-order spherical-harmonics fit) may be computed each frame for active probes. That is derived data built from existing traces, not a second probe system and not additional rays.

**Specular view for glossy and rough surfaces [Designed, partly validated].** Read C0, C1, or C2 along the reflected direction, blending by effective roughness (Section 4.3). Convex curvature widens effective roughness (Section 12).

**Exact-ray tier for sharp surfaces [Validated as a separate per-pixel path; integration Designed].** Probe grids cannot make a mirror. A C0 direction bin spans about 50°, and a probe also sits up to half a voxel away from the surface point (a Monte Carlo estimate over random offsets puts the resulting parallax error at about 4° on average and about 6.7° at the 95th percentile for an object 1 m away). Sharp surfaces therefore trace from the true surface point along the true reflected direction (Section 11.2), under the same interval and merge rules as the probe tier.

### 4.3 Roughness-to-tier mapping

Starting values from the prototype, which were tuned visually only:

| Blend | Original spec | Prototype |
| :--- | :--- | :--- |
| Exact-ray tier | $r \le 0.15$ | Weight $1 - r/0.16$, reaching 0 at $r = 0.16$ |
| C0 → C1 | $0.15 < r \le 0.40$ | $0 \le r \le 0.25$ |
| C1 → C2 | $0.40 < r \le 1.00$ | $0.25 < r \le 0.65$ |

With SSPT in front, these thresholds may shift and need retuning.

---

## 5. Scene Representation & Tracing Interface

### 5.1 Contract **[Designed]**

Cascade, merge, and caustic code must not depend on how the scene is stored. They need one capability: *what does a ray hit inside $[t_{\min}, t_{\max}]$, and what are the surface's properties?*

| Query | Used by | Returns |
| :--- | :--- | :--- |
| `TraceClosest` | Probe intervals, exact-ray tier, caustic caster search | Hit distance, position, normal, material id, `surfaceFlags`, optional $\kappa$ |
| `TraceOccluded` | Light visibility in cache updates and hit lighting | Boolean |

### 5.2 Backends

| Backend | Strengths | Limits | Typical use |
| :--- | :--- | :--- | :--- |
| **Sparse voxel scene (SVO)** | Variable resolution; carries the attributes needed for hit lighting; compute-only | Blocky silhouettes at coarse leaf sizes (visible in sharp mirrors); update cost for dynamic geometry; needs a build pipeline | **Default**, and the source of off-screen hit lighting |
| Hardware RT (`RayQuery`) | Exact triangles, dynamic scenes | Needs RT-capable GPU | Optional fast path |
| Global SDF volume | Cheap long rays | Needs SDF generation from meshes; thin objects limited by resolution | Far field |
| Triangle BVH in compute | Exact; any GPU | Build/refit and traversal cost | Near field, small casters |
| Analytic primitives | Exact and trivial for planes and spheres | Special cases only | Water plane, hero casters |

Backends can be chosen **per cascade level**, because each level traces a different distance range. A special-surface layer (such as an analytic water plane) can be combined with the primary backend by taking the nearer hit.

### 5.3 Interface sketch (illustrative, not compiled)

```slang
struct SceneRay {
    float3 origin;
    float3 direction;
    float  tMin;
    float  tMax;
    uint   surfaceMask;    // 0 = report every hit; otherwise only hits whose surfaceFlags intersect the mask
};

struct SceneHit {
    bool   hit;
    float  t;
    float3 position;
    float3 normal;         // geometric normal, facing the ray origin
    uint   materialId;
    uint   surfaceFlags;   // Bit 0: CurvedReflector, Bit 1: RefractiveCausticCaster
    float  meanCurvature;  // kappa; 0 when the backend has no curvature data
    uint   leafIndex;      // SVO leaf for hit lighting; 0xFFFFFFFF if the backend has none
};

interface ISceneTracer {
    SceneHit TraceClosest(SceneRay ray);
    bool     TraceOccluded(SceneRay ray);
}

// Cascade code is written against the interface only; Slang specializes the generic at compile time.
float4 TraceInterval<T : ISceneTracer>(T scene, float3 origin, float3 dir, float tMin, float tMax)
{
    SceneRay ray = { origin, dir, tMin, tMax, 0u };
    SceneHit h = scene.TraceClosest(ray);
    if (h.hit) {
        // radiance = EvaluateHitRadiance(h, ...) from Section 6.4, then return float4(radiance, 0.0)
    }
    return float4(0.0, 0.0, 0.0, 1.0);   // miss: full transmittance to the upper cascade
}
```

### 5.4 SVO leaf payload and sizing **[Proposed]**

Leaf size grows with distance from the camera and shrinks near mirrors and casters, where tracing quality is most visible.

| Field | Approx. size |
| :--- | :--- |
| Albedo (8:8:8) + roughness (8) | 4 B |
| Normal (octahedral, 2 × 16) | 4 B |
| Metallic (8) + flags (8) + material id (16) | 4 B |
| Emissive (RGB9E5) | 4 B |
| Cached diffuse radiance (RGB9E5) | 4 B |
| Last-touched and last-updated frame stamps (2 × 16) | 4 B |
| **Total per leaf** | **24 B** |

As a sizing example, 8 Mi leaves is 192 MiB, before tree-node overhead. This is an order-of-magnitude figure, not a measurement.

### 5.5 Rules

1. No cascade, merge, resolve, or caustic code may reference SDF, BVH, SVO, or `RayQuery` types. Only backend implementations may.
2. A backend with no curvature data returns $\kappa = 0$, which degrades to flat-surface behavior.
3. Anything missing from the active backend is invisible to mirrors, GI, and caustics. Scene coverage is a content-pipeline concern.

---

## 6. Off-Screen Lighting **[Proposed]**

### 6.1 The problem

When a path hits something off-screen, the renderer needs the light leaving that point toward the path. The screen has no data for it, and the Forward+ tile light lists have no entry for lights outside the view. Something world-space must supply three things: what the surface is, which lights reach it, and how much light that adds up to.

### 6.2 Why a global G-buffer holding light data does not work

A G-buffer is a per-pixel record of one view, so off-screen points have no pixel. A *global* version has to be a sparse, unbounded, world-space structure, which is what the SVO already is, so that part of the instinct is right. The problem is storing *light* in it. Three different things have been merged, and they change at different rates:

- **Surface attributes** (albedo, normal, material) rarely change.
- **Light sources** are few but change often, and some matter far from where they are.
- **Lit results** change whenever either of the above changes, and the specular part also depends on the viewer, so it cannot be stored per location at all.

### 6.3 The solution: three world-space pieces

| Piece | Lives in | Role |
| :--- | :--- | :--- |
| Surface attributes | SVO leaves | What the surface is |
| Light sources | World light tree | A few importance-sampled lights per point, chosen from all lights |
| Cached lit radiance (diffuse only) | SVO leaves | Pre-summed outgoing diffuse light, updated lazily |

The viewer-dependent specular part is never cached. It comes from the RC, from an exact bounce, or from an analytic highlight (Section 6.4).

### 6.4 Hit radiance

For a hit at point $\mathbf{x}$ with normal $\mathbf{n}$, seen along direction $\omega_o$:

$$L_{\text{hit}} = L_{\text{emit}} + (1 - m)\, L_{\text{diffuse,cache}} + F(\omega_o, \mathbf{n})\, L_{\text{spec}}$$

where $m$ is metallic, $F$ is Fresnel, and $L_{\text{spec}}$ is the reflected-direction radiance at the hit. It comes from one of three sources:

1. **Exact bounce**, if the hit is sharp and bounce budget remains.
2. **RC specular lookup** at $\mathbf{x}$ along the reflected direction, otherwise.
3. **Optional analytic highlight** for the sun and a few dominant lights from the light tree, with visibility from `TraceOccluded`. This is only for sharp hits, because the cache holds diffuse light only and would otherwise lose glints.

```slang
// Illustrative sketch, not compiled.
float3 EvaluateHitRadiance(SceneHit h, LitLeaf leaf, float3 viewDir)
{
    float3 R   = reflect(viewDir, h.normal);
    float3 F0  = lerp(float3(0.04), leaf.albedo, leaf.metallic);
    float3 F   = F0 + (1.0 - F0) * pow(1.0 - saturate(dot(h.normal, -viewDir)), 5.0);
    float3 spec = SampleRadianceSpecular(h.position + h.normal * 0.02, h.normal, R, leaf.roughness);
    return leaf.emissive + (1.0 - leaf.metallic) * leaf.cachedDiffuse + F * spec;
}
```

### 6.5 Cache update loop

Updating a voxel is the expensive part (lights plus visibility), so it runs on a budget, not on every hit.

1. **Demand.** When a trace hits a leaf, it sets a touched flag. Lights or movers changing near a leaf mark it dirty, reusing the existing dirty-mover volumes.
2. **Selection.** Each frame, a compute pass builds an update list from touched and dirty leaves, prioritizing by staleness, up to a fixed leaf budget. Untouched leaves stop being updated and eventually age out of the working set.
3. **Evaluation per leaf:**
   - Direct: importance-sample K emitter points (K = 1–4) from the **world light tree** (Section 6.6): an emitter first, then a point on its surface. Each is weighted by 1/pdf and multiplied by visibility from `TraceOccluded` (or a shadow map where one covers the point). Directional lights are always evaluated.
   - The temporal blend in the next step is also the denoiser: it averages the noisy per-frame light samples over time. A higher weight on new samples reduces lag but increases noise.
   - Indirect: the diffuse view of the RC at the leaf center along its normal.
   - Store $\text{albedo}/\pi \times (E_{\text{direct}} + E_{\text{indirect}})$, blended with the previous value for stability, and clamped.
4. **Multi-bounce** falls out of the loop: the RC trace reads the cache, and the cache reads the RC from the previous frame. Albedo below 1 keeps the feedback bounded; clamping guards against spikes.

```slang
// Illustrative sketch, not compiled.
[numthreads(64, 1, 1)]
void UpdateLeafLighting(uint3 tid : SV_DispatchThreadID)
{
    uint   leafIdx = updateList[tid.x];            // budgeted, prioritized
    LitLeaf leaf   = leaves[leafIdx];
    float3 p       = LeafCenterWorld(leafIdx);
    float3 E       = float3(0.0);

    E += EvalDirectionalLights(p, leaf.normal);    // sun etc.: always evaluated, shadowed

    for (uint k = 0; k < kLightSamples; ++k) {     // K samples: pick an emitter from the tree, then a point on it
        EmitterSample s = SampleLightTree(p, leaf.normal, rng);   // emitter, point on its surface, emitter normal, pdf
        E += EvalEmitterSample(s, p, leaf.normal)                 // emission * both cosines / distance^2
           * EmitterVisibility(s, p, leaf.normal)                 // TraceOccluded toward the sampled point
           / (s.pdf * kLightSamples);
    }
    E += SampleRadianceIrradiance(p + leaf.normal * 0.02, leaf.normal);           // diffuse view of the RC

    float3 newDiffuse = leaf.albedo * E / 3.14159265;
    leaf.cachedDiffuse = lerp(leaf.cachedDiffuse, newDiffuse, kBlend);
    leaf.lastUpdatedFrame = frameIndex;
    leaves[leafIdx] = leaf;
}
```

### 6.6 World light tree (very large numbers of custom-shaped emitters)

A per-cell list with a cap cannot hold "practically infinite" lights: either the cap drops real contributions or the lists grow without bound. The design therefore never loops over lights. It **importance-samples** them from a hierarchy, so shading cost depends on the number of samples taken, not the number of emitters.

- **Emitters, not points.** Each light is an *emitter*: a shape (in any representation), an emission (color, intensity, optional texture), and a transform. Tree leaves are emitters. A leaf stores bounds, total power, and an orientation cone for its emitting side; internal nodes aggregate their children. For a diffuse emitter, power is $\pi \cdot L_e \cdot A$ (average emission times area). Directional lights stay in a separate small list and are always evaluated.
- **Splitting.** Large or elongated emitters are split into several leaves (for example clusters of triangles or sub-regions), so the tree can choose the nearer part. Otherwise a long strip light is judged by one centroid and sampled badly up close.
- **Two-level sampling.**
  1. Walk the tree from the root to pick an emitter. At each node, choose a child with probability proportional to its estimated contribution to the shading point (power, distance to bounds, cone angle). Cost is O(log N). Distant clusters of weak emitters are picked as a whole, so crowds of far lights act as aggregates.
  2. Pick a point on that emitter with its shape sampler:

     | Shape representation | Point sampler |
     | :--- | :--- |
     | Triangle mesh | Per-mesh table over triangles weighted by emitted power (alias table or CDF), built at load; then a uniform barycentric point |
     | Analytic shapes (sphere, disk, rectangle, cylinder, tube) | Analytic area sampling; solid-angle sampling where available, which is less noisy for large nearby emitters |
     | SDF / procedural / voxelized | Sample a power-weighted emissive SVO leaf and a point on its surface (accuracy limited by leaf size), or sample a proxy mesh |
     | Textured emission | Optional power table over texels, so bright regions are picked more often |

- **Estimator.** K samples per point (K = 1–4). Each sample is rejected if the sampled point faces away from the shading point, which also handles self-occlusion of non-convex shapes. Surviving samples get a visibility test and 1/pdf weighting. The result is unbiased but noisy; sampling uniformly by area is especially noisy for large nearby emitters.
- **Noise control.** Where results persist over time the noise averages out: the SVO cache's temporal blend (Section 6.5) accumulates samples across frames, and the froxel cache does the same for caustics. For on-screen direct lighting, add reservoir-style reuse across neighboring pixels and frames, plus the denoiser.
- **Update cost.** Static emitters are built into the tree once. Emitters that move, toggle, or flicker are refit each frame, so per-frame cost follows the number of *changed* emitters. A deforming or animated emissive shape also needs its sampler table rebuilt. Emitters outside the streamed world are not in the tree.
- **Limits.** The count is not literally unbounded: the tree must fit in memory, and the number of changing emitters sets the refit cost. Sizing examples (illustrative only): 1 M emitters is about 2 M tree nodes, or about 64 MB at 32 B per node; a 10 k-triangle emissive mesh needs a 10 k-entry sampler table, about 80 KB at 8 B per entry.

### 6.7 Light tiers, proxies, and double counting

Not every emitter needs a shadowed sample. There are three tiers:

1. **The sun and a few dominant lights** are always evaluated explicitly, with shadows, outside the sampler.
2. **Tree-sampled emitters** are the explicit tier for custom shapes: K shadowed samples per point regardless of how many emitters exist, giving crisp shadows and accurate direct lighting.
3. **Emissive-only shapes** (neon, screens, lamp arrays, emissive particles) exist only as emissive voxels in the SVO. Their light arrives through RC rays at a cost independent of how many there are. The trade-offs: no crisp shadows or highlights, resolution limited by leaf size, and small intense shapes are hard to capture with fixed probe directions.

Which shapes go where is an authoring flag, optionally suggested automatically from power and size (for example, promote a shape to explicit when its estimated contribution to nearby surfaces exceeds a threshold). The threshold is unvalidated.

Rules:

- A shape's *lighting* comes from one place: explicit sampling (tiers 1 and 2) or the RC (tier 3), never both.
- Mirrors, refraction, and SSPT must still be able to *see* explicit shapes. Each explicit shape is therefore also stored in the SVO as emissive voxels flagged `VisibleOnly`. Such a proxy is seen by rays but adds no light to the RC.

### 6.8 Shadows

Visibility uses `TraceOccluded` through the active backend by default, because it works off-screen and its cost is bounded by the update budget (only updated leaves are shaded, with K shadow rays per leaf no matter how many lights exist). Existing shadow maps can be used wherever they cover the point.

### 6.9 Known limits

- **Latency.** The cache reflects light changes after a delay of one or more frames, so fast-moving lights may look laggy.
- **Light leaking and thin geometry** depend on SVO leaf size.
- **Explicit emitters and rough reflections.** Because explicit shapes add no light to the RC, they do not appear in rough or glossy RC reads. Sharp reflections still see them through exact rays and the `VisibleOnly` proxy.
- **Noise.** Stochastic light sampling is noisy per frame. The cache blend trades noise against lag, and a fast-changing light shows both.
- **Glints.** Glossy highlights from lights on off-screen hits exist only through the optional analytic tier.
- **Dynamic geometry** needs SVO updates every frame it moves (Appendix A).
- **No prototype evidence.** The prototype lit hits with sun N·L only and no shadows, so it provides no validation of this section.

---

## 7. Cost Model

All numbers below are arithmetic from the design, not measurements.

| Item | Count / size |
| :--- | :--- |
| RC probe rays per frame (C0 + C1 + C2, before demand culling) | 2.10 M + 1.05 M + 0.52 M = 3.67 M |
| Exact-ray tier worst case (1080p, every pixel smooth, 3 bounces) | 6.2 M rays |
| Rejected alternative: C0 at about 1° resolution (about $200 \times 200$ bins) | About 5.2 B rays, about 42 GB |
| SVO example (8 Mi leaves × 24 B) | 192 MiB |
| Light tree example (1 M emitters, about 2 M nodes × 32 B) | About 64 MB |
| Shape sampler table (10 k-triangle emissive mesh, 8 B per entry) | About 80 KB |

The prototype ran at about 15 fps in a browser on an Intel Core Ultra 5 integrated GPU (user-reported, not profiled). Its dominant cost is probably the caustic gather, evaluated up to 10 times per pixel in the fog march, which the froxel cache in Section 13 is meant to remove. SSPT cost depends on its own sampling and denoising settings and is not estimated here.

---

## 8. Host Implementation (`ReflectionCascadeSystem.hpp` / `.cpp`)

The C++ host manages toroidal clipmap snapping, dynamic-mover bounding spheres, indirect dispatch buffers, and ping-pong texture descriptors. `ReflectionCascadeFrameUBO` is the host-side mirror of `ReflectionCascadeUBO` in Section 9; keep the two layouts in sync. The SVO updates, light tree, and cache update list are not yet covered by this code.

| Constant | Value | Field |
| :--- | :--- | :--- |
| Cascade levels | 3 | `kNumLevels` |
| Mover cap per frame | 64 | `frameFlags.y` |
| Multi-bounce | enabled | `frameFlags.z` |
| Max mirror bounces | 3 | `frameFlags.w` |
| Interval overlap | 0.18 | `rangeInfo.z` |

```cpp
// ReflectionCascadeSystem.hpp
#pragma once
#include <array>
#include <cstdint>
#include <cmath>
#include <vector>
#include <glm/glm.hpp>

struct alignas(16) CascadeLevelUniforms {
    glm::uvec4 gridDims;      // xyz = probe count, w = octDim (4, 8, or 16)
    glm::ivec4 toroidalOffset;// xyz = ring-buffer wrap offset, w = levelIndex
    glm::vec4  clipOrigin;    // xyz = snapped world center, w = voxelSizeMeters
    glm::vec4  rangeInfo;     // x = tStart, y = tEnd, z = overlapFactor, w = hasUpperCascade
};

struct alignas(16) DynamicMoverSphere {
    glm::vec4 centerAndRadius; // xyz = world center, w = influence radius
};

struct alignas(16) ReflectionCascadeFrameUBO {
    glm::vec4 camPosTime;      // xyz = camera world pos, w = elapsed time
    glm::vec4 camForwardRough; // xyz = forward vector, w = global roughness bias
    glm::uvec4 frameFlags;     // x = frameIndex, y = moverCount, z = enableMultiBounce, w = maxMirrorBounces
    CascadeLevelUniforms levels[3];
};

class ReflectionCascadeSystem {
public:
    static constexpr uint32_t kNumLevels = 3;

    struct LevelConfig {
        glm::uvec3 gridDims;
        uint32_t   octDim;
        float      voxelSize;
        float      tStart;
        float      tEnd;
    };

    void Initialize();
    void UpdateFrame(const glm::vec3& cameraPos,
                     const glm::vec3& cameraForward,
                     float elapsedTime,
                     uint32_t frameIndex,
                     const std::vector<DynamicMoverSphere>& dynamicMovers);

    const ReflectionCascadeFrameUBO& GetFrameUBO() const { return m_ubo; }

private:
    std::array<LevelConfig, kNumLevels> m_configs = {{
        { {64, 32, 64},  4, 0.1875f, 0.0f, 1.5f  }, // C0: 12m x 6m x 12m
        { {32, 16, 32},  8, 1.1250f, 1.5f, 6.0f  }, // C1: 36m x 18m x 36m
        { {16,  8, 16}, 16, 7.5000f, 6.0f, 32.0f }  // C2: 120m x 60m x 120m
    }};

    std::array<glm::ivec3, kNumLevels> m_prevSnappedCoord{};
    ReflectionCascadeFrameUBO m_ubo{};
    bool m_firstFrame = true;
};
```

```cpp
// ReflectionCascadeSystem.cpp
#include "ReflectionCascadeSystem.hpp"
#include <algorithm>

void ReflectionCascadeSystem::Initialize() {
    m_firstFrame = true;
    for (uint32_t i = 0; i < kNumLevels; ++i) {
        m_prevSnappedCoord[i] = glm::ivec3(0);
    }
}

void ReflectionCascadeSystem::UpdateFrame(
    const glm::vec3& cameraPos,
    const glm::vec3& cameraForward,
    float elapsedTime,
    uint32_t frameIndex,
    const std::vector<DynamicMoverSphere>& dynamicMovers)
{
    m_ubo.camPosTime      = glm::vec4(cameraPos, elapsedTime);
    m_ubo.camForwardRough = glm::vec4(glm::normalize(cameraForward), 0.0f);
    m_ubo.frameFlags      = glm::uvec4(
        frameIndex,
        static_cast<uint32_t>(std::min<size_t>(dynamicMovers.size(), 64)),
        1u, // enableMultiBounce
        3u  // maxMirrorBounces
    );

    for (uint32_t i = 0; i < kNumLevels; ++i) {
        const auto& cfg = m_configs[i];

        // Snap camera position to integer voxel grid to prevent translation shimmer
        glm::ivec3 snappedCoord = glm::ivec3(glm::floor(cameraPos / cfg.voxelSize));
        glm::vec3  snappedWorld = glm::vec3(snappedCoord) * cfg.voxelSize;

        // Toroidal ring-buffer offset wraps modulo gridDims
        glm::ivec3 gridI = glm::ivec3(cfg.gridDims);
        glm::ivec3 toroidOffset = ((snappedCoord % gridI) + gridI) % gridI;

        auto& lvlUbo = m_ubo.levels[i];
        lvlUbo.gridDims       = glm::uvec4(cfg.gridDims, cfg.octDim);
        lvlUbo.toroidalOffset = glm::ivec4(toroidOffset, static_cast<int32_t>(i));
        lvlUbo.clipOrigin     = glm::vec4(snappedWorld, cfg.voxelSize);
        lvlUbo.rangeInfo      = glm::vec4(
            cfg.tStart,
            cfg.tEnd,
            0.18f, // interval overlap
            (i + 1 < kNumLevels) ? 1.0f : 0.0f
        );

        m_prevSnappedCoord[i] = snappedCoord;
    }
    m_firstFrame = false;
}
```

---

## 9. Shared Slang Module (`ReflectionCascadeCommon.slang`)

Toroidal clipmap coordinate mapping, octahedral encoding with border wrapping, and bilateral probe interpolation using the G-Buffer normal and position.

| Function | Purpose |
| :--- | :--- |
| `WorldProbeToToroidalTexel` | Logical probe index → physical (ring-wrapped) texel; this makes scrolling zero-copy |
| `LogicalProbeToWorldPos` | World-space center of a probe |
| `WorldPosToLogicalGrid` | Continuous logical grid coordinate for a world position |
| `OctEncode` / `OctDecode` | Direction ↔ octahedral UV |
| `OctWrapCoord` | Wraps texel coordinates across octahedral map edges |
| `SampleToroidalCascade` | Trilinear-in-space, bilinear-in-direction lookup with plane-distance weighting to reject wall leaks |

```slang
// ReflectionCascadeCommon.slang
module ReflectionCascadeCommon;

public struct CascadeLevelData {
    public uint4 gridDims;       // xyz = grid dims, w = octDim
    public int4  toroidalOffset; // xyz = ring offset, w = level
    public float4 clipOrigin;    // xyz = snapped world center, w = voxelSize
    public float4 rangeInfo;     // x = tStart, y = tEnd, z = overlap, w = hasUpper
};

public struct ReflectionCascadeUBO {
    public float4 camPosTime;
    public float4 camForwardRough;
    public uint4  frameFlags;
    public CascadeLevelData levels[3];
};

// -----------------------------------------------------------------------------
// 1. Toroidal Clipmap Addressing (Zero-Copy Scrolling)
// -----------------------------------------------------------------------------
public int3 WorldProbeToToroidalTexel(int3 logicalProbeIdx, CascadeLevelData lvl) {
    int3 dims = int3(lvl.gridDims.xyz);
    return ((logicalProbeIdx + lvl.toroidalOffset.xyz) % dims + dims) % dims;
}

public float3 LogicalProbeToWorldPos(int3 logicalProbeIdx, CascadeLevelData lvl) {
    float3 halfExtent = float3(lvl.gridDims.xyz) * 0.5 * lvl.clipOrigin.w;
    return lvl.clipOrigin.xyz - halfExtent + (float3(logicalProbeIdx) + 0.5) * lvl.clipOrigin.w;
}

public float3 WorldPosToLogicalGrid(float3 worldPos, CascadeLevelData lvl) {
    float3 halfExtent = float3(lvl.gridDims.xyz) * 0.5 * lvl.clipOrigin.w;
    float3 minCorner  = lvl.clipOrigin.xyz - halfExtent;
    return (worldPos - minCorner) / lvl.clipOrigin.w - 0.5;
}

// -----------------------------------------------------------------------------
// 2. Octahedral Mapping & Edge Wrapping
// -----------------------------------------------------------------------------
public float2 OctEncode(float3 nIn) {
    float3 n = nIn / (abs(nIn.x) + abs(nIn.y) + abs(nIn.z) + 1e-7);
    if (n.y < 0.0) {
        float2 signNotZero = float2(n.x >= 0.0 ? 1.0 : -1.0, n.z >= 0.0 ? 1.0 : -1.0);
        n.xz = (1.0 - abs(n.zx)) * signNotZero;
    }
    return n.xz * 0.5 + 0.5;
}

public float3 OctDecode(float2 uv) {
    float2 f = uv * 2.0 - 1.0;
    float3 n = float3(f.x, 1.0 - abs(f.x) - abs(f.y), f.y);
    float t  = saturate(-n.y);
    n.x += (n.x >= 0.0) ? -t : t;
    n.z += (n.z >= 0.0) ? -t : t;
    return normalize(n);
}

public int2 OctWrapCoord(int2 c, int dim) {
    float2 uv = (float2(c) + 0.5) / float(dim);
    if (uv.x < 0.0) { uv.x = -uv.x;       uv.y = 1.0 - uv.y; }
    if (uv.x > 1.0) { uv.x = 2.0 - uv.x;  uv.y = 1.0 - uv.y; }
    if (uv.y < 0.0) { uv.y = -uv.y;       uv.x = 1.0 - uv.x; }
    if (uv.y > 1.0) { uv.y = 2.0 - uv.y;  uv.x = 1.0 - uv.x; }
    return clamp(int2(floor(uv * float(dim))), int2(0), int2(dim - 1));
}

// -----------------------------------------------------------------------------
// 3. G-Buffer Bilateral Cascade Sampling (Zero Voxel Quantization Artifacts)
// -----------------------------------------------------------------------------
public float3 SampleToroidalCascade(
    Texture3D<float4> cascTex,
    CascadeLevelData  lvl,
    float3            worldPos,
    float3            gbufferNormal,
    float3            reflDir,
    float             roughness)
{
    int3   dims      = int3(lvl.gridDims.xyz);
    int    octDim    = int(lvl.gridDims.w);
    float3 gridCoord = WorldPosToLogicalGrid(worldPos, lvl);

    int3   p0 = clamp(int3(floor(gridCoord)), int3(0), dims - 1);
    int3   p1 = clamp(p0 + 1, int3(0), dims - 1);
    float3 f  = saturate(gridCoord - float3(p0));

    float2 octUV   = OctEncode(normalize(reflDir));
    float2 octGrid = octUV * float(octDim) - 0.5;
    int2   oBase   = int2(floor(octGrid));
    int2   o00     = OctWrapCoord(oBase, octDim);
    int2   o11     = OctWrapCoord(oBase + int2(1), octDim);
    float2 octFrac = saturate(octGrid - float2(oBase));

    float3 accum     = float3(0.0);
    float  weightSum = 0.0;

    [unroll]
    for (int dz = 0; dz < 2; ++dz) {
        int   lz = (dz == 1) ? p1.z : p0.z;
        float wz = (dz == 1) ? f.z  : (1.0 - f.z);

        [unroll]
        for (int dy = 0; dy < 2; ++dy) {
            int   ly = (dy == 1) ? p1.y : p0.y;
            float wy = (dy == 1) ? f.y  : (1.0 - f.y);

            [unroll]
            for (int dx = 0; dx < 2; ++dx) {
                int   lx = (dx == 1) ? p1.x : p0.x;
                float wx = (dx == 1) ? f.x  : (1.0 - f.x);

                int3   logicalIdx = int3(lx, ly, lz);
                float3 probePos   = LogicalProbeToWorldPos(logicalIdx, lvl);

                // Exact analytic plane-distance rejection using G-Buffer normal
                float planeDist   = dot(probePos - worldPos, gbufferNormal);
                float planeWeight = smoothstep(-lvl.clipOrigin.w * 0.35, lvl.clipOrigin.w * 0.15, planeDist);
                float w           = wx * wy * wz * max(planeWeight, 0.01);

                int3 physCoord = WorldProbeToToroidalTexel(logicalIdx, lvl);
                int  bx        = physCoord.x * octDim;
                int  by        = physCoord.y * octDim;

                float3 c00 = cascTex.Load(int4(bx + o00.x, by + o00.y, physCoord.z, 0)).rgb;
                float3 c10 = cascTex.Load(int4(bx + o11.x, by + o00.y, physCoord.z, 0)).rgb;
                float3 c01 = cascTex.Load(int4(bx + o00.x, by + o11.y, physCoord.z, 0)).rgb;
                float3 c11 = cascTex.Load(int4(bx + o11.x, by + o11.y, physCoord.z, 0)).rgb;

                float3 octSample = lerp(lerp(c00, c10, octFrac.x), lerp(c01, c11, octFrac.x), octFrac.y);
                accum     += octSample * w;
                weightSum += w;
            }
        }
    }

    return accum / max(weightSum, 1e-5);
}
```

---

## 10. Demand-Driven Probe Marking (`MarkActiveProbes.slang`)

Instead of updating every probe in the cascade volumes, this pass marks only probes needed by the G-Buffer or by reflected rays, and checks whether each probe intersects any `DynamicMoverSphere` (or a newly scrolled clipmap border). It samples one representative pixel per $4 \times 4$ tile. `ReconstructWorldPos` is an engine-specific helper that is not defined here.

```slang
// MarkActiveProbes.slang
import ReflectionCascadeCommon;

[[vk::binding(0, 0)]] ConstantBuffer<ReflectionCascadeUBO> ubo;
[[vk::binding(1, 0)]] StructuredBuffer<float4>           dynamicMovers; // xyz = pos, w = radius
[[vk::binding(2, 0)]] Texture2D<float>                   gbufferDepth;
[[vk::binding(3, 0)]] Texture2D<float4>                  gbufferNormalRough;
[[vk::binding(4, 0)]] RWStructuredBuffer<uint>           probeDemandMask; // 1 bit per probe

bool IsProbeImpactedByMovers(float3 probePos, float tMax, uint moverCount) {
    for (uint i = 0; i < moverCount; ++i) {
        float4 m = dynamicMovers[i];
        if (distance(probePos, m.xyz) <= (m.w + tMax)) {
            return true;
        }
    }
    return false;
}

void MarkProbeNeighborhood(float3 worldPos, uint levelIdx) {
    CascadeLevelData lvl = ubo.levels[levelIdx];
    int3 dims = int3(lvl.gridDims.xyz);
    int3 base = clamp(int3(floor(WorldPosToLogicalGrid(worldPos, lvl))), int3(0), dims - 1);

    // Mark 2x2x2 trilinear footprint around sample point
    for (int z = 0; z <= 1; ++z)
    for (int y = 0; y <= 1; ++y)
    for (int x = 0; x <= 1; ++x) {
        int3 p = clamp(base + int3(x, y, z), int3(0), dims - 1);
        if (IsProbeImpactedByMovers(LogicalProbeToWorldPos(p, lvl), lvl.rangeInfo.y, ubo.frameFlags.y)) {
            int3 phys = WorldProbeToToroidalTexel(p, lvl);
            uint flatIdx = uint((phys.z * dims.y + phys.y) * dims.x + phys.x);
            InterlockedOr(probeDemandMask[flatIdx >> 5], 1u << (flatIdx & 31u));
        }
    }
}

[shader("compute")]
[numthreads(8, 8, 1)]
void CSMain(uint3 tid : SV_DispatchThreadID) {
    // Run at quarter-res (e.g. 4x4 tile representative pixels) for minimal overhead
    uint2 pix = tid.xy * 4;
    float depth = gbufferDepth.Load(int3(pix, 0));
    if (depth <= 0.0 || depth >= 1.0) return;

    float4 normRough = gbufferNormalRough.Load(int3(pix, 0));
    float  roughness = normRough.w;

    // Reconstruct worldPos & viewDir from depth (engine-specific helper)
    float3 worldPos = ReconstructWorldPos(pix, depth);
    float3 viewDir  = normalize(worldPos - ubo.camPosTime.xyz);
    float3 reflDir  = reflect(viewDir, normRough.xyz);

    // 1. Mark probes needed directly at the visible surface
    MarkProbeNeighborhood(worldPos + normRough.xyz * 0.15, roughness < 0.25 ? 0 : 1);

    // 2. For glossy/mirror surfaces, march coarse virtual ray to mark bounced probes
    if (roughness < 0.20) {
        float3 virtualProbePos = worldPos + reflDir * 2.5;
        MarkProbeNeighborhood(virtualProbePos, 1);
    }
}
```

---

## 11. Cascade Tracing

### 11.1 Probe Trace & Multi-Bounce Merge (`TraceAndMergeCascade.slang`)

Traces each active probe's octahedral directions across $[t_{\text{start}}, t_{\text{end}}]$ and merges the result with Cascade N+1.

> **Reference instantiation.** The listing uses hardware ray tracing (`RayQuery`) directly and keeps its own hit lighting (`EvaluateHitDirectLighting`) and an inline multi-bounce term. In the unified design, replace `TraceIntervalRayQuery` with `TraceInterval<T : ISceneTracer>` (Section 5.3), and replace **both** the direct-lighting call and the inline multi-bounce block with `EvaluateHitRadiance` (Section 6.4). Keeping both would count the bounce twice.

**Per-thread flow**

1. Decode the logical probe index from `activeProbeList` (`gid.z`) and map it to its physical toroidal texel.
2. Decode the octahedral direction for this thread (`gid.xy`).
3. Compute $[t_{\min}, t_{\max}]$, extending the start by the overlap factor above C0.
4. Trace the interval. **Hit:** shade it and return alpha = 0. **Miss:** return alpha = 1.
5. If an upper cascade exists and transmittance remains, add `alpha × farRadiance` from it and set alpha to 0.
6. Write the result to the physical texel of `currCascadeOut`.

```slang
// TraceAndMergeCascade.slang
import ReflectionCascadeCommon;

[[vk::binding(0, 0)]] ConstantBuffer<ReflectionCascadeUBO> ubo;
[[vk::binding(1, 0)]] RaytracingAccelerationStructure      sceneTLAS;
[[vk::binding(2, 0)]] Texture3D<float4>                    upperCascadeTex;
[[vk::binding(3, 0)]] Texture3D<float4>                    prevCascade0Tex;
[[vk::binding(4, 0)]] Texture3D<float4>                    prevSelfTex;
[[vk::binding(5, 0)]] RWTexture3D<float4>                  currCascadeOut;
[[vk::binding(6, 0)]] StructuredBuffer<uint>               activeProbeList; // Compacted via stream compaction

float4 TraceIntervalRayQuery(float3 origin, float3 dir, float tMin, float tMax) {
    RayDesc ray;
    ray.Origin    = origin;
    ray.Direction = dir;
    ray.TMin      = max(tMin, 0.005);
    ray.TMax      = tMax;

    RayQuery<RAY_FLAG_CULL_BACK_FACING_TRIANGLES | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> q;
    q.TraceRayInline(sceneTLAS, RAY_FLAG_NONE, 0xFF, ray);
    q.Proceed();

    if (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT) {
        float  hitT   = q.CommittedRayT();
        float3 hitPos = origin + dir * hitT;
        float3 hitN   = GetTriangleWorldNormal(q); // Fetch from vertex/index buffer

        // Evaluate direct lighting + Forward+ lights at hitPos
        float3 radiance = EvaluateHitDirectLighting(hitPos, hitN, q);

        // Multi-bounce specular feedback from previous frame's Cascade 0
        if (ubo.frameFlags.z == 1u) {
            float3 bounceDir = reflect(dir, hitN);
            float3 bounceRad = SampleToroidalCascade(
                prevCascade0Tex, ubo.levels[0], hitPos + hitN * 0.12, hitN, bounceDir, 0.15
            );
            float fresnel = 0.04 + 0.96 * pow(1.0 - saturate(dot(-dir, hitN)), 5.0);
            radiance += bounceRad * fresnel;
        }
        return float4(radiance, 0.0); // Alpha = 0.0 (opaque hit -> zero transmittance)
    }

    return float4(0.0, 0.0, 0.0, 1.0); // Alpha = 1.0 (miss -> full transmittance to upper cascade)
}

[shader("compute")]
[numthreads(8, 8, 1)]
void CSMain(uint3 gid : SV_DispatchThreadID, uniform uint levelIdx) {
    CascadeLevelData lvl    = ubo.levels[levelIdx];
    uint             octDim = lvl.gridDims.w;

    // gid.z indexes into the compacted activeProbeList!
    uint packedProbeCoord = activeProbeList[gid.z];
    int3 logicalIdx = int3(
        int(packedProbeCoord & 0x3FFu),
        int((packedProbeCoord >> 10) & 0x3FFu),
        int((packedProbeCoord >> 20) & 0x3FFu)
    );

    int3   physCoord     = WorldProbeToToroidalTexel(logicalIdx, lvl);
    int3   texCoord      = int3(physCoord.x * int(octDim) + int(gid.x), physCoord.y * int(octDim) + int(gid.y), physCoord.z);
    float3 probeWorldPos = LogicalProbeToWorldPos(logicalIdx, lvl);

    float2 octUV  = (float2(gid.xy) + 0.5) / float(octDim);
    float3 rayDir = OctDecode(octUV);

    float overlap = lvl.rangeInfo.z;
    float span    = lvl.rangeInfo.y - lvl.rangeInfo.x;
    float tMin    = (levelIdx == 0u) ? 0.0 : max(0.05, lvl.rangeInfo.x - span * overlap);
    float tMax    = lvl.rangeInfo.y;

    float4 intervalRad = TraceIntervalRayQuery(probeWorldPos, rayDir, tMin, tMax);

    // Radiance-Transmittance Merge with Upper Cascade (N + 1)
    if (lvl.rangeInfo.w > 0.5 && intervalRad.a > 0.001) {
        CascadeLevelData upperLvl = ubo.levels[levelIdx + 1u];
        float3 farRad = SampleToroidalCascade(
            upperCascadeTex, upperLvl, probeWorldPos, rayDir, rayDir, 0.2
        );
        intervalRad.rgb += intervalRad.a * farRad;
        intervalRad.a    = 0.0;
    }

    currCascadeOut[texCoord] = intervalRad;
}
```

### 11.2 Exact-Ray Tier for Sharp Surfaces

1. **Eligibility.** Effective roughness (after curvature widening) is below the exact-ray threshold (0.16 in the prototype). Roughness gates the tier; metallic and F0 set how strongly the result contributes, so smooth dielectrics such as glass, water, and polished floors still reflect, weighted by Fresnel.
2. **Ray setup.** Origin is the surface point offset along the G-Buffer normal; direction is the view vector reflected about that normal. When SSPT stage 1 exits, the ray continues from the exit point instead.
3. **Trace** with `TraceClosest`. The tier is demand-driven by construction, since it runs only for smooth pixels.
4. **Hit handling**, by `surfaceFlags` and material:
   * *Mirror / curved reflector:* multiply throughput by the Fresnel-weighted tint, reflect, and continue up to `maxMirrorBounces`. When the budget is spent, stop tracing and read the RC at that point along the reflected direction, which keeps the per-pixel ray count bounded.
   * *Refractive (glass):* split by Fresnel. The reflected part reads the RC; the transmitted part refracts through the object and continues.
   * *Participating medium / water:* attenuate throughput by distance (Beer-Lambert), refract or totally internally reflect at the interface, and continue.
   * *Other surfaces:* evaluate `EvaluateHitRadiance` and stop.
5. **Miss.** Transmittance stays 1; the path continues into the RC and sky through the merge formula.
6. **Blend.** The resolve pass fades from the exact-ray result to the RC result across the roughness range in Section 4.3.

The prototype's per-pixel path (3 bounces, water crossing, glass refraction, mirror reflection, absorption) is the reference for this tier.

---

## 12. Unified Mesh Curvature Gradient

A one-time compute pass at mesh load (or per frame for deforming water and cloth) precomputes local **mean surface curvature** $\kappa = \tfrac{1}{2} \nabla \cdot \mathbf{N}$. That attribute drives two features:

1. **Curved-mirror cone divergence.** Convex surfaces ($\kappa > 0$) shift their cascade blend toward C1/C2 to prevent specular aliasing; concave surfaces ($\kappa < 0$) stay sharp in C0.
2. **Gather-based caustics (no photon tracing, no atomics).** Concave or refractive interfaces focus light onto diffuse receivers with analytical focal gain

   $$G = \frac{1}{\lvert 1 + d \cdot \kappa \rvert}$$

**Curvature sources.** $\kappa$ reaches the cascade code through `SceneHit.meanCurvature`. The per-vertex bake below is the primary source for mesh backends. The prototype baked $\kappa$ into a 3D volume from its SDF (96×48×96, once per scene), which also works behind the interface, and an SVO could store it per leaf.

### 12.1 Mesh-Load Curvature Bake (`BakeMeshCurvature.slang`)

Dispatched once per static mesh. Reads vertex positions, normals, and a CSR 1-ring adjacency list, and writes one `CurvatureOut` record per vertex:

| Field | Meaning |
| :--- | :--- |
| `meanCurvature` | Signed normal divergence: $> 0$ convex, $< 0$ concave, $0$ flat |
| `focalDistance` | Optical focal length $\lvert 1 / (2\kappa) \rvert$ for mirrors |
| `slopeVariance` | Local normal roughness / micro-ripple energy |
| `surfaceFlags` | Bit 0: `CurvedReflector`; Bit 1: `RefractiveCausticCaster` |

```slang
// BakeMeshCurvature.slang (Dispatched once per static mesh at asset load)
struct VertexData {
    float3 position;
    float3 normal;
};

struct CurvatureOut {
    float  meanCurvature;   // Signed normal divergence: >0 convex, <0 concave, 0 flat
    float  focalDistance;   // Optical focal length |1 / (2 * kappa)| for mirrors
    float  slopeVariance;   // Local normal roughness / micro-ripple energy
    uint   surfaceFlags;    // Bit 0: CurvedReflector, Bit 1: RefractiveCausticCaster
};

[[vk::binding(0, 0)]] StructuredBuffer<VertexData>     vertices;
[[vk::binding(1, 0)]] StructuredBuffer<uint>           adjacencyOffsets; // CSR 1-ring prefix offsets
[[vk::binding(2, 0)]] StructuredBuffer<uint>           adjacencyNeighbors;
[[vk::binding(3, 0)]] RWStructuredBuffer<CurvatureOut> curvatureBuffer;

[shader("compute")]
[numthreads(64, 1, 1)]
void CSMain(uint3 tid : SV_DispatchThreadID, uniform uint vertexCount, uniform uint flags) {
    uint vIdx = tid.x;
    if (vIdx >= vertexCount) return;

    float3 p0 = vertices[vIdx].position;
    float3 n0 = normalize(vertices[vIdx].normal);

    uint start = adjacencyOffsets[vIdx];
    uint end   = adjacencyOffsets[vIdx + 1];

    float signedSlopeSum = 0.0;
    float dotSpreadSum   = 0.0;
    uint  neighborCount  = 0;

    for (uint e = start; e < end; ++e) {
        uint   nIdx = adjacencyNeighbors[e];
        float3 dp   = vertices[nIdx].position - p0;
        float  distSq = dot(dp, dp);
        if (distSq < 1e-8) continue;

        float3 dn = normalize(vertices[nIdx].normal) - n0;

        // Directional normal gradient: >0 when normals fan out (convex), <0 when converging (concave)
        signedSlopeSum += dot(dn, dp) / distSq;
        dotSpreadSum   += 1.0 - saturate(dot(n0, normalize(vertices[nIdx].normal)));
        neighborCount++;
    }

    float kappa = (neighborCount > 0) ? (signedSlopeSum / float(neighborCount)) : 0.0;
    float variance = (neighborCount > 0) ? (dotSpreadSum / float(neighborCount)) : 0.0;

    CurvatureOut outData;
    outData.meanCurvature = kappa;
    outData.focalDistance = (abs(kappa) > 1e-4) ? (0.5 / abs(kappa)) : 1e4;
    outData.slopeVariance = variance;
    outData.surfaceFlags  = flags;
    curvatureBuffer[vIdx] = outData;
}
```

### 12.2 Runtime Integration

Widens effective roughness for convex surfaces, where the reflected ray cone spreads with distance. Shared by the trace and resolve shaders.

```slang
// Helper used by both ResolveReflections.slang and TraceAndMergeCascade.slang
float ComputeCurvatureEffectiveRoughness(float baseRoughness, float meanCurvature, float estHitDist) {
    // Convex surfaces (kappa > 0) widen the reflected ray cone over distance d
    float geometricSpread = saturate(max(meanCurvature, 0.0) * estHitDist * 2.0);
    return saturate(sqrt(baseRoughness * baseRoughness + geometricSpread * geometricSpread));
}
```

---

## 13. Caustic Cascades & Participating Media

Rather than separate hard-coded equations for water waves, fluted glass, curved mirrors, or god-ray shafts, all refractive and reflective interfaces and participating media share **two reverse-gather operators**. Caustic Cascades stay separate from the RC because they are a computed gather, not a stored radiance field.

### 13.1 Spatially-Varying Irradiance Field $E(\mathbf{x})$ **[Validated in the prototype]**

Given an evaluation point $\mathbf{x}$ (a surface hit, or a sample inside a medium) and a caster intersection $\mathbf{p}_s$ with normal $\mathbf{N}(\mathbf{p}_s)$ and curvature $\kappa(\mathbf{p}_s)$:

- **Normal** steers the reverse-gather ray via `refract` or `reflect`. This covers macro-curved lenses and chalices as well as fluted or grooved glass.
- **Curvature** scales flux density through the lensmaker Jacobian $G = 1 / \lvert 1 + d \cdot \kappa_{\text{opt}} \rvert$, per RGB channel (`ior + (ch - 1) * dispersion`), against emitter points importance-sampled from the **world light tree** (Section 6.6, including points on custom-shaped emitters), plus the global directional list.
- **Caster search is backend-neutral:** casters are found with `TraceClosest` along the light direction, using `surfaceMask` to select curved or refractive surfaces. The prototype did this by sphere-tracing its SDF, plus analytic tests for the water plane and fluted panel.
- **Compound chaining:** each interface outputs a bent ray and a gain $G_1$; a second upstream caster multiplies in $G_2$, so water ripples warp the caustics of submerged glass.
- **Off-screen persistence:** casters and lights live in world-space structures, so caustics stay active at screen edges even when the caster is off-screen.

### 13.2 Participating Media & God Rays (Froxel Grid)

- God rays are participating-medium scattering ($\sigma_s \cdot P(\cos\theta, g)$, Henyey-Greenstein phase) that samples the same $E(\mathbf{x})$ along the view ray, paired with Beer-Lambert extinction ($\exp(-\sigma_t \cdot d)$).
- **Implementation target [Designed]:** inject $E(\mathbf{x})$ once per frame into a $160 \times 90 \times 64$ `RGBA16F` froxel volume (`float` ALU math for full-rate FP32 on Pascal) and integrate trilinearly. The prototype did **not** use a froxel cache; it evaluated $E(\mathbf{x})$ about 10 times per pixel. The expected saving is inferred from the code and unprofiled.

### 13.3 Reference Implementation (`EvaluateBentLightCaustic.slang`)

Evaluates single-stage or two-stage cascaded caustics at any 3D point `recvPos`, used identically by surface lighting, the exact-ray tier, and froxel injection.

| Parameter | Meaning |
| :--- | :--- |
| `recvPos` | Point being lit (surface hit or volume sample) |
| `casterPos`, `casterNormal`, `kappa` | First caster intersection, its normal, and its mean curvature |
| `isRefractive` | Refract through the caster (true) or reflect off it (false) |
| `isDualInterface` | Model entry and exit surfaces (sphere or shell) rather than a single interface |
| `baseIor`, `dispersion` | Index of refraction and per-channel spread |
| `sunDir`, `sunRadiance` | Directional light |
| `pointLightPos`, `pointLightRadiance` | A single point light |
| `hasSecondCaster`, `caster2Pos`, `caster2Normal`, `kappa2` | Optional stage-2 caster (for example water surface over a submerged orb); uses IOR 1.333 |

**Differences from the prototype's version.** The prototype computed the exit normal from its scene representation at an estimated exit point (the listing approximates it with a sphere), scaled dispersion by 1.4, used lobe exponents of 18/14 for the sun and 16 for the point light (the listing uses 16 for both), and evaluated the water chain inside the function. The listing also takes one point light, while Section 13.1 calls for tree-sampled lights.

```slang
// EvaluateBentLightCaustic.slang
// Evaluates single-stage or 2-stage cascaded caustics at any 3D point recvPos
// (used identically by G-Buffer surface lighting, Reflection Cascades, and Froxel Volume Injection)
float3 EvaluateBentLightCaustic(
    float3 recvPos,
    float3 casterPos,
    float3 casterNormal,
    float  kappa,
    bool   isRefractive,
    bool   isDualInterface,
    float  baseIor,
    float  dispersion,
    float3 sunDir,
    float3 sunRadiance,
    float3 pointLightPos,
    float3 pointLightRadiance,
    bool   hasSecondCaster,
    float3 caster2Pos,
    float3 caster2Normal,
    float  kappa2)
{
    float3 toCaster = casterPos - recvPos;
    float  d1       = length(toCaster);
    if (d1 < 1e-3) return float3(0.0);
    float3 rayToCaster = toCaster / d1;

    float3 totalCaustic = float3(0.0);

    [unroll]
    for (int ch = 0; ch < 3; ++ch) {
        float chIor = max(baseIor + (float(ch) - 1.0) * dispersion, 1.05);
        float3 bentDir = float3(0.0);
        float3 exitPos = casterPos;
        float  kappaOpt1 = 0.0;

        if (isRefractive) {
            float3 r1 = refract(rayToCaster, -casterNormal, isDualInterface ? (1.0 / chIor) : chIor);
            if (dot(r1, r1) < 1e-4) r1 = reflect(rayToCaster, -casterNormal);
            if (isDualInterface) {
                // Exit interface approximation along sphere/shell thickness
                exitPos = casterPos + r1 * 0.85;
                float3 exitNormal = normalize(exitPos - (casterPos - casterNormal * 0.42));
                bentDir = refract(r1, exitNormal, chIor);
                if (dot(bentDir, bentDir) < 1e-4) bentDir = reflect(r1, exitNormal);
                kappaOpt1 = kappa * (chIor - 1.0) * 0.72;
            } else {
                bentDir = r1;
                kappaOpt1 = kappa * (chIor - 1.0) * 0.85;
            }
        } else {
            bentDir = reflect(rayToCaster, casterNormal);
            kappaOpt1 = 2.0 * kappa * 0.75;
        }

        float focalGain = clamp(1.0 / max(abs(1.0 + d1 * kappaOpt1), 0.16), 0.35, 6.2);

        // Optional Stage-2 upstream caster (e.g., Water Wave Surface -> Submerged Glass Orb)
        if (hasSecondCaster) {
            float d2 = length(caster2Pos - exitPos);
            float3 bentDir2 = refract(bentDir, -caster2Normal, 1.333);
            if (dot(bentDir2, bentDir2) < 1e-4) bentDir2 = reflect(bentDir, -caster2Normal);
            float focalGain2 = clamp(1.0 / max(abs(1.0 + d2 * kappa2 * 0.333 * 0.90), 0.22), 0.45, 3.8);
            focalGain = clamp(focalGain * focalGain2, 0.35, 8.5);
            bentDir = bentDir2;
            exitPos = caster2Pos;
        }

        float sunAlign = pow(saturate(dot(bentDir, sunDir)), 16.0);
        float3 toPt    = pointLightPos - exitPos;
        float  ptDist  = length(toPt);
        float  ptAlign = pow(saturate(dot(bentDir, toPt / max(ptDist, 1e-3))), 16.0);
        float  ptAtten = 1.0 / (1.0 + ptDist * ptDist * 0.32);

        float chFlux = (sunRadiance[ch] * sunAlign + pointLightRadiance[ch] * ptAlign * ptAtten) * focalGain;
        totalCaustic[ch] += chFlux;
    }

    return totalCaustic;
}
```

---

## 14. Production Checklist

1. **SSPT is the screen-space stage.** No separate SSR pass and no Hi-Z extra. Define exit conditions (Section 2) and a thickness tolerance early, since they determine how much work lands in the world fallback.
2. **One hit-lighting function everywhere.** Screen hits, SVO cache updates, and probe-ray hits must share the same BRDF, light model, and shadow source, or the screen edge will show a seam. Fade between screen and world results near the border.
3. **Light rule.** Each light is explicit (sun, dominant, or tree-sampled) or emissive geometry (RC), never both; visible lamps get `VisibleOnly` proxies in the SVO.
4. **Budget the cache.** Fix a per-frame leaf update budget and the light sample count K, and profile both with GPU timestamp queries before tuning thresholds.
5. **Roughness mapping.** Start with the Section 4.3 values and retune with SSPT in place.
6. **Toroidal slice invalidation.** Whenever `snappedCoord != m_prevSnappedCoord` in `UpdateFrame`, flag the newly entered boundary plane (`x == 0` or `x == dims.x - 1`, and likewise for Y and Z) in `probeDemandMask`, so newly scrolled space is populated that same frame.
7. **Backend per level.** Choose a trace backend per cascade level and verify that every caster, mirror, and refractive object exists in it.

---

## 15. Prototype Findings

A single-file WebGPU/WGSL sandbox implemented a subset of this design: three-level cascades, per-pixel SDF tracing, a curvature volume, caustic gathers, and fog. About 15 fps was observed on an Intel Core Ultra 5 iGPU in a browser (user-reported, not profiled).

### 15.1 What it validated

- **Compute-only tracing is enough.** Mirrors, glass, water, caustics, and fog shafts all worked without hardware RT or a BVH.
- **Three-level octahedral cascades with top-down merge** (4×4, 8×8, 16×16; ping-pong; transmittance in alpha) give usable glossy and rough reflections.
- **One curvature field drives** both convex cone widening and concave/refractive caustic focusing.
- **World-space reflections show off-screen content.**
- **One $E(\mathbf{x})$ field** serves surface caustics and god rays.

### 15.2 How it differs from this spec

| This spec | Prototype |
| :--- | :--- |
| SSPT stage 1 in front | Per-pixel SDF tracing for primary visibility; no raster, no SSPT |
| Camera-snapped toroidal clipmaps (12 → 36 → 120 m) | One fixed 9 × 5.8 × 9 m volume; all levels cover the same space |
| Demand marking, compaction, indirect dispatch | Every C0 probe traced every frame; C1/C2 update on alternating checkerboard halves |
| Backend-neutral tracing interface | Hand-written analytic SDF called directly |
| Hit lighting from the SVO cache and light tree | Sun N·L and a few hard-coded emitters, no shadows |
| Multi-bounce through the cache and RC | None in the cascades; 3 per-pixel bounces for sharp mirrors only |
| Per-vertex mesh curvature bake | 3D curvature volume baked from the SDF |
| $E(\mathbf{x})$ cached in a froxel volume | Evaluated directly, about 10 times per pixel |
| Interval overlap 0.18 | No overlap |

### 15.3 Defects found in the prototype (do not port)

1. **Merge off-by-one.** When a child direction reads its parent cascade, the 2×2 block of parent directions starts one texel late (`2i + 1` instead of `2i`). A numeric check shows the averaged parent directions are off from the child direction by 32° on average (up to 55°) when C0 reads C1, and 17° on average (up to 29°) when C1 reads C2, versus 2.4° and 0.6° for the correct block.
2. **Water invisible to the cascades.** Probe rays marched only the solid scene, so underwater probes saw the sky with no refraction or total internal reflection.
3. **Nearest-parent merge** with no spatial interpolation gives blocky results.
4. **Fixed volume with clamped lookups** smears reflections near its edges. The clipmaps solve this.
5. **Thin objects skipped.** The minimum march step grows with level (0.03, 0.06, 0.12 m), so upper cascades can step past thin geometry.
6. **No shadows** in surface or bounce lighting.
7. **IOR mismatch.** The water surface used the 1.38 slider; chained refraction used a hard-coded 1.333.
8. **Suspected filtering artifacts.** Horizon striping and contour banding on ripples look like unfiltered high-frequency water normals and hard checker albedo. Unconfirmed.

---

## Appendix A: Open Issues & Inconsistencies

**Unspecified or unvalidated in this revision**

1. **Off-screen lighting (Section 6) is untested.** Open questions: cache latency, leaking at coarse leaf sizes, a good leaf update budget, and stability of the cache-to-RC feedback loop.
2. **SVO pipeline.** Not specified: building it from meshes, the rule for variable leaf size, GPU updates for moving or skinned geometry, and memory behavior when the camera moves fast.
3. **World light tree.** Not specified: the build and refit algorithm, the contribution estimate used to choose children, the value of K, how on-screen direct lighting combines Forward+ tile lists with stochastic sampling (or replaces them), and the reuse and denoising scheme.
4. **SSPT details** are outside this document: sampling, thickness heuristic, denoiser, and temporal reuse. Only the hand-off contract in Section 2 is defined.
5. **Glossy lookups from C1/C2 omit the near segment.** Cascade texels are stored merged, so a C1 texel contains only radiance from its interval start (1.5 m) outward, and a C2 texel only from 6 m outward. Near geometry is therefore missing from glossy reads at higher cascades. Options: keep unmerged C0 interval data, or let the SSPT and exact-ray stages cover the near field.
6. **Diffuse view details.** Solid-angle weights, the optional per-probe SH reduction, and light-leak behavior through thin walls are not specified.
7. **Backend implementations** are not specified: SVO traversal, SDF generation from meshes, compute BVH, and the special-surface layer for water.
8. **Referenced but not specified:** `ResolveReflections.slang`, probe compaction and indirect arguments, clearing of `probeDemandMask`, the exact-ray shader, and the froxel injection pass.
9. **Engine helpers left undefined:** `ReconstructWorldPos`, `GetTriangleWorldNormal`, `EvaluateHitDirectLighting`.
10. **API coverage.** The header lists Vulkan 1.3 and D3D12, but all bindings use `[[vk::binding]]` and no D3D12 root-signature mapping is described.
11. **Naming.** Code still uses `ReflectionCascade*` identifiers for the RC.

**Logic that differs from the prose**

12. **Probe marking is gated on movers.** In `MarkProbeNeighborhood`, bits are set only when `IsProbeImpactedByMovers` returns true. A visible probe with no nearby mover is never marked (with zero movers, nothing is marked), contradicting the description.
13. **Scroll invalidation is described but not implemented.** `m_prevSnappedCoord` is stored but never compared, `m_firstFrame` is never read, and no code flags the newly entered slice.
14. **Index-space mismatch.** `probeDemandMask` is indexed by physical toroidal texel, while `TraceAndMergeCascade` decodes `activeProbeList` as logical indices (10 bits per axis). The compaction pass must convert.
15. **Upper-cascade lookup arguments.** `SampleToroidalCascade(upperCascadeTex, upperLvl, probeWorldPos, rayDir, rayDir, 0.2)` passes `rayDir` as the G-Buffer normal, so plane-distance rejection uses the ray direction; the function's `roughness` parameter is never used.
16. **Unused uploads.** `maxMirrorBounces` and the global roughness bias are written by the host but read by no provided shader.
17. **Light list vs. signature.** `EvaluateBentLightCaustic` takes one sun and one point light, while Section 13.1 calls for tree-sampled lights.

**Tuning values**

18. **Unexplained constants.** `EvaluateBentLightCaustic` contains many magic numbers (for example 0.85, 0.42, 0.72, 0.75, 0.333, 0.90, and the gain clamps 0.35–6.2 / 0.45–3.8 / 8.5), and several shaders use fixed offsets (0.15, 0.12, 2.5). A constants table with rationale would help.

**Custom-shaped emitters**

19. **Not yet specified:** the sampler for each shape representation, emitter splitting rules, the rule for promoting a shape from emissive-only to explicit, handling of animated or deforming emitters (sampler tables must be rebuilt), and textured emission. Explicit emitters also do not appear in rough or glossy RC reads; adding their radiance to the RC would double count diffuse direct light unless the diffuse view masks them.