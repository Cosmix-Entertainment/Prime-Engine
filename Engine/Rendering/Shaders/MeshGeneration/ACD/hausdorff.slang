// Faithful 1:1 port of the WGSL hausdorff shader.
//
#include "common.slang"

static const float HD_RESOLUTION = 2000.0;
static const float HD_MIN_SAMPLES = 1000.0;

uint hd_wang(uint seedIn)
{
    uint seed = (seedIn ^ 61u) ^ (seedIn >> 16u);
    seed = seed * 9u;
    seed = seed ^ (seed >> 4u);
    seed = seed * 0x27d4eb2du;
    seed = seed ^ (seed >> 15u);
    return seed;
}

float hd_tri_area(float3 a, float3 b, float3 c)
{
    return 0.5 * length(cross(b - a, c - a));
}

float hd_seg_sq(float3 p, float3 a, float3 b)
{
    float3 ab = b - a; float3 ap = p - a;
    float ab2 = dot(ab, ab);
    float t = (ab2 > 1e-20) ? (dot(ap, ab) / ab2) : 0.0;
    t = clamp(t, 0.0, 1.0);
    float3 d = ap - t * ab;
    return dot(d, d);
}

float hd_tri_sq(float3 p, float3 a, float3 b, float3 c)
{
    float3 ab = b - a; float3 ac = c - a; float3 ap = p - a;
    float3 n = cross(ab, ac);
    float n2 = dot(n, n);
    if (n2 < 1e-20)
    {
        float3 bp = p - b; float3 cp = p - c;
        return min(dot(ap, ap), min(dot(bp, bp), dot(cp, cp)));
    }
    float d00 = dot(ab, ab); float d01 = dot(ab, ac); float d02 = dot(ab, ap);
    float d11 = dot(ac, ac); float d12 = dot(ac, ap);
    float inv = 1.0 / (d00 * d11 - d01 * d01);
    float u = (d11 * d02 - d01 * d12) * inv;
    float v = (d00 * d12 - d01 * d02) * inv;
    if (u >= 0.0 && v >= 0.0 && u + v <= 1.0)
    {
        float dist = dot(n, ap);
        return (dist * dist) / n2;
    }
    return min(hd_seg_sq(p, a, b), min(hd_seg_sq(p, b, c), hd_seg_sq(p, c, a)));
}

groupshared uint hd_run;
groupshared uint hd_tot;

// Sample mesh m into scratch[base .. base + 3*cap) -- only sample indices in
// [sliceLo, sliceHi) are written; returns the total sample count.
uint hd_sample(uint vOff, uint tOff, uint nt, uint base, uint cap, uint sliceLo, uint sliceHi, uint lid)
{
    // total area
    float area = 0.0;
    for (uint t = lid; t < nt; t += 256u)
    {
        uint3 tr = tri(tOff, t);
        area += hd_tri_area(vert(vOff, tr.x), vert(vOff, tr.y), vert(vOff, tr.z));
    }
    float total = reduce_f(area, lid);
    float res = floor(HD_RESOLUTION * total);
    if (res < HD_MIN_SAMPLES) { res = HD_MIN_SAMPLES; }
    // renamed from `step` to avoid shadowing the HLSL/Slang intrinsic
    uint triStep = (float(nt) > res) ? (nt / uint(res)) : 0u;
    // per-triangle counts, chunked exclusive scan, sample generation
    if (lid == 0u) { hd_run = 0u; }
    GroupMemoryBarrierWithGroupSync();
    uint nChunks = (nt + 255u) / 256u;
    for (uint c = 0u; c < nChunks; c++)
    {
        uint t = c * 256u + lid;
        uint N = 0u;
        float3 pa = float3(0.0); float3 pb = pa; float3 pc = pa;
        if (t < nt)
        {
            uint3 tr = tri(tOff, t);
            pa = vert(vOff, tr.x); pb = vert(vOff, tr.y); pc = vert(vOff, tr.z);
            float ta = hd_tri_area(pa, pb, pc);
            uint areaCount = (total > 1e-20) ? uint(floor(res / total * ta)) : 0u;
            if (float(nt) > res)
            {
                N = (areaCount > 0u) ? areaCount : (((t % max(triStep, 1u)) == 0u) ? 1u : 0u);
            }
            else
            {
                N = (areaCount > 0u) ? areaCount : (((t % 2u) == 0u) ? 1u : 0u);
            }
        }
        uint baseRun = hd_run;
        ScanR sc = scan_u(N, lid);
        uint off = baseRun + sc.prefix;
        for (uint k = 0u; k < N; k++)
        {
            uint idx = off + k;
            if (idx < cap && idx >= sliceLo && idx < sliceHi)
            {
                uint ha = hd_wang(t * 65537u + k);
                uint hb = hd_wang(ha + 0x9e3779b9u);
                float ra = float(ha & 0xFFFFFFu) / float(0xFFFFFFu);
                float rb = float(hb & 0xFFFFFFu) / float(0xFFFFFFu);
                float sqa = sqrt(ra);
                float3 s = (1.0 - sqa) * pa + sqa * (1.0 - rb) * pb + sqa * rb * pc;
                uint w = base + 3u * idx;
                scratch[w] = asuint(s.x); scratch[w + 1u] = asuint(s.y); scratch[w + 2u] = asuint(s.z);
            }
        }
        if (lid == 255u) { hd_run = baseRun + sc.total; }
        GroupMemoryBarrierWithGroupSync();
    }
    if (lid == 0u) { hd_tot = min(hd_run, cap); }
    // workgroupUniformLoad(&hd_tot): barrier, load, barrier
    GroupMemoryBarrierWithGroupSync();
    uint n = hd_tot;
    GroupMemoryBarrierWithGroupSync();
    // storageBarrier(); workgroupBarrier();
    DeviceMemoryBarrierWithGroupSync();
    GroupMemoryBarrierWithGroupSync();
    return n;
}

// max over samples [lo, hi) in scratch[base..) of the squared distance to mesh m
float hd_directed_sq(uint base, uint lo, uint hi, uint vOff, uint tOff, uint nt, uint lid)
{
    float worst = 0.0;
    for (uint i = lo + lid; i < hi; i += 256u)
    {
        uint w = base + 3u * i;
        float3 p = float3(asfloat(scratch[w]), asfloat(scratch[w + 1u]), asfloat(scratch[w + 2u]));
        float best = 1e30;
        for (uint t = 0u; t < nt; t++)
        {
            uint3 tr = tri(tOff, t);
            float d = hd_tri_sq(p, vert(vOff, tr.x), vert(vOff, tr.y), vert(vOff, tr.z));
            best = min(best, d);
        }
        worst = max(worst, best);
    }
    return reduce_max_f(worst, lid);
}

[shader("compute")]
[numthreads(256, 1, 1)]
void hausdorff(uint3 wg : SV_GroupID, uint3 lid3 : SV_GroupThreadID)
{
    uint lid = lid3.x;
    uint g = wg_linear(wg);
    // P.nJobs pairs, P.hullChunkSize workgroups per pair (sample slices of 256)
    uint pair = g / P.hullChunkSize;
    uint slice = g % P.hullChunkSize;
    if (pair >= P.nJobs) { return; }
    PartDesc a = parts[pair];
    PartDesc b = parts[P.nJobs + pair];
    if (lid == 0u) { sh_dims = uint4(a.nt, b.nt, a.eOff, a.ne); }
    // workgroupUniformLoad(&sh_dims): barrier, load, barrier
    GroupMemoryBarrierWithGroupSync();
    uint4 dims = sh_dims;
    GroupMemoryBarrierWithGroupSync();
    uint ntA = dims.x; uint ntB = dims.y;
    uint base = dims.z; uint cap = dims.w;
    if (ntA == 0u || ntB == 0u) { return; }
    uint capA = cap / 2u; uint capB = cap - capA;
    // slices index the concatenated sample range [0, capA + capB)
    uint lo = slice * 256u; uint hi = lo + 256u;
    uint nsA = hd_sample(a.vOff, a.tOff, ntA, base, capA, lo, hi, lid);
    uint nsB = hd_sample(b.vOff, b.tOff, ntB, base + 3u * capA, capB,
                         (lo > capA) ? (lo - capA) : 0u,
                         (hi > capA) ? (hi - capA) : 0u, lid);
    float worst = 0.0;
    if (lo < nsA) { worst = max(worst, hd_directed_sq(base, lo, min(hi, nsA), b.vOff, b.tOff, ntB, lid)); }
    uint loB = (lo > capA) ? (lo - capA) : 0u; uint hiB = (hi > capA) ? (hi - capA) : 0u;
    if (hiB > loB && loB < nsB) { worst = max(worst, hd_directed_sq(base + 3u * capA, loB, min(hiB, nsB), a.vOff, a.tOff, ntA, lid)); }
    if (lid == 0u)
    {
        uint orig;
        InterlockedMax(ctr[8u + pair], asuint(sqrt(worst)), orig);
    }
}