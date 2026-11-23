// Faithful 1:1 port of the shared WGSL prelude.
// Include with `#include "common.slang"` (textual, like the concatenated WGSL source).
#pragma once

// ---------------------------------------------------------------------------
// Structs
// ---------------------------------------------------------------------------
struct Params
{
    uint itemsInBase; uint nItemsIn; uint itemsOutBase; uint jobBase;
    uint width; uint nEdgeCuts; uint edgeStride; uint totalWidth;
    float minEdgeDist; uint level; uint totalLevels; uint partBase;
    uint vBase; uint vCap; uint tBase; uint tCap;
    uint eBase; uint eCap; uint sCap; uint edgePlaneBase;
    uint hullChunkBase; uint hullSlabWords; float unused22; uint nChildParts;
    uint nJobs; uint hullSlabBase; uint hullChunkSize; uint exportBase;
    uint exportStride; uint lastLevel; uint pad4; uint nSeeds;
};

struct PartDesc
{
    uint vOff; uint nv; uint tOff; uint nt;
    uint eOff; uint ne; float meshVol; float hullVol;
    uint4 planeIds;
    uint nPlanes; uint flags; uint pad0; uint pad1;
};

struct ItemDesc
{
    uint partIds[8];
    uint np; uint srcPart; uint initialCut; uint nLevels;
    float levelCosts[4];
    uint flags; uint parentItem; uint cutIdx; uint pad0;
};

struct Job
{
    float4 plane;
    uint parentItem; uint parentPart; uint valid; uint cutIdx;
    uint cnt[8];   // posNv posNt posNe negNv negNt negNe posKept negKept
    uint off[8];   // posV posT posE negV negT negE scratch pad
};

// ---------------------------------------------------------------------------
// Resources (all @group(0) in the WGSL source)
// ---------------------------------------------------------------------------
[[vk::binding(0, 0)]] ConstantBuffer<Params>        P;
[[vk::binding(1, 0)]] RWStructuredBuffer<uint>      pool;
[[vk::binding(2, 0)]] RWStructuredBuffer<PartDesc>  parts;
[[vk::binding(3, 0)]] RWStructuredBuffer<ItemDesc>  items;
[[vk::binding(4, 0)]] RWStructuredBuffer<Job>       jobs;
[[vk::binding(5, 0)]] RWStructuredBuffer<float4>    planes;
[[vk::binding(6, 0)]] RWStructuredBuffer<uint>      scratch;
[[vk::binding(7, 0)]] RWStructuredBuffer<uint>      ctr;   // was array<atomic<u32>>; use Interlocked* on it

// ---------------------------------------------------------------------------
// Constants
// ---------------------------------------------------------------------------
static const uint CTR_V = 0u; static const uint CTR_T = 1u; static const uint CTR_E = 2u; static const uint CTR_S = 3u;
static const uint CTR_OVERFLOW = 4u; static const uint CTR_HULLFAIL = 5u; static const uint CTR_NPOVER = 6u; static const uint CTR_PRUNED = 7u;
static const uint NONE = 0xffffffffu;
static const float K_RV = 0.3;
static const float PI = 3.14159265358979;

uint wg_linear(uint3 wg) { return wg.y * 65535u + wg.x; }

// ---------------------------------------------------------------------------
// Pool accessors
// ---------------------------------------------------------------------------
float3 vert(uint off, uint i)
{
    uint b = P.vBase + off + 3u * i;
    return float3(asfloat(pool[b]), asfloat(pool[b + 1u]), asfloat(pool[b + 2u]));
}
void put_vert(uint off, uint i, float3 p)
{
    uint b = P.vBase + off + 3u * i;
    pool[b] = asuint(p.x); pool[b + 1u] = asuint(p.y); pool[b + 2u] = asuint(p.z);
}
uint3 tri(uint off, uint t)
{
    uint b = P.tBase + off + 3u * t;
    return uint3(pool[b], pool[b + 1u], pool[b + 2u]);
}
void put_tri(uint off, uint t, uint a, uint b, uint c)
{
    if (P.lastLevel != 0u) { return; }
    uint k = P.tBase + off + 3u * t;
    pool[k] = a; pool[k + 1u] = b; pool[k + 2u] = c;
}
float3 edge_p(uint off, uint e)
{
    uint b = P.eBase + 8u * (off + e);
    return float3(asfloat(pool[b]), asfloat(pool[b + 1u]), asfloat(pool[b + 2u]));
}
float3 edge_q(uint off, uint e)
{
    uint b = P.eBase + 8u * (off + e) + 3u;
    return float3(asfloat(pool[b]), asfloat(pool[b + 1u]), asfloat(pool[b + 2u]));
}
uint edge_plane(uint off, uint e) { return pool[P.eBase + 8u * (off + e) + 6u]; }
void put_edge(uint off, uint e, float3 p, float3 q, uint pl)
{
    if (P.lastLevel != 0u) { return; }
    uint b = P.eBase + 8u * (off + e);
    pool[b] = asuint(p.x); pool[b + 1u] = asuint(p.y); pool[b + 2u] = asuint(p.z);
    pool[b + 3u] = asuint(q.x); pool[b + 4u] = asuint(q.y); pool[b + 5u] = asuint(q.z);
    pool[b + 6u] = pl; pool[b + 7u] = 0u;
}

float3 plane_point(float4 pl)
{
    float n2 = max(dot(pl.xyz, pl.xyz), 1e-30);
    return -pl.w * pl.xyz / n2;
}

// Divergence-theorem anchor for a part bounded by the given planes. If the
// anchor lies on every plane, every open loop contributes zero and the volume
// of the uncapped mesh is exact. Two planes: a point on their line. Three
// planes: their common point. Parallel pairs fall back to the newest plane
// and rely on the per-edge correction for the others.
// (The WGSL `var pl = plIn;` copy is dropped: it only existed because WGSL
// parameters can't be dynamically indexed. Slang passes arrays by value.)
float3 anchor_for(float4 pl[4], uint n)
{
    if (n == 0u) { return float3(0.0); }
    if (n == 1u) { return plane_point(pl[0]); }
    if (n >= 3u)
    {
        float3 n1 = pl[n - 3u].xyz; float3 n2 = pl[n - 2u].xyz; float3 n3 = pl[n - 1u].xyz;
        float det = dot(n1, cross(n2, n3));
        if (abs(det) > 1e-4)
        {
            float e1 = -pl[n - 3u].w; float e2 = -pl[n - 2u].w; float e3 = -pl[n - 1u].w;
            return (e1 * cross(n2, n3) + e2 * cross(n3, n1) + e3 * cross(n1, n2)) / det;
        }
    }
    float4 a = pl[n - 2u]; float4 b = pl[n - 1u];
    float3 L = cross(a.xyz, b.xyz);
    float l2 = dot(L, L);
    if (l2 > 1e-8)
    {
        float e1 = -a.w; float e2 = -b.w;
        return (e1 * cross(b.xyz, L) + e2 * cross(L, a.xyz)) / l2;
    }
    return plane_point(b);
}

float tri_flux(float3 a, float3 b, float3 c, float3 o)
{
    return dot(a - o, cross(b - o, c - o)) / 6.0;
}
// Flux of the implicit cap triangle (c, q, p) closing open edge p->q, where c
// is any point in the edge's plane. Zero when the anchor o lies in that plane.
float edge_term(float3 p, float3 q, float3 c, float3 o)
{
    return dot(c - o, cross(q - o, p - o)) / 6.0;
}

float rv_cost(float meshVol, float hullVol)
{
    float gap = max(hullVol - meshVol, 0.0);
    return K_RV * pow((3.0 / (4.0 * PI)) * gap, 1.0 / 3.0);
}

// Three-state vertex sign relative to the plane (PC_EPS as in plane_cut.cuh).
static const float PC_EPS = 1e-6;
int vsign(float d) { return (d > PC_EPS) ? 1 : ((d < -PC_EPS) ? -1 : 0); }

// Sutherland-Hodgman clip of one triangle against a half-space. side is +1
// for the positive half, -1 for the negative half. Entries of src are
// 0..2 (original vertex k) or 4+k (intersection on edge k->k+1). On-plane
// vertices are kept by both sides; intersections only occur on edges whose
// endpoints have strictly opposite signs, so no degenerate pieces arise.
// (WGSL zero-initialises `var`; Slang doesn't, hence the explicit (T)0.)
struct Poly { uint n; uint src[4]; };
Poly clip_tri(int3 sg, int side)
{
    Poly p = (Poly)0;
    p.n = 0u;
    for (uint k = 0u; k < 3u; k++)
    {
        uint q = (k + 1u) % 3u;
        int sp = sg[k] * side; int sq = sg[q] * side;
        if (sp >= 0) { p.src[p.n] = k; p.n += 1u; }
        if (sg[k] != 0 && sg[q] != 0 && sp * sq < 0) { p.src[p.n] = 4u + k; p.n += 1u; }
    }
    return p;
}
struct PolyStats { uint ntri; uint nnew; uint nedge; };
// Triangles (fan), intersection vertices and on-plane edges produced by a polygon.
PolyStats poly_stats(Poly p, int3 sg)
{
    PolyStats st = (PolyStats)0;
    st.ntri = (p.n >= 3u) ? (p.n - 2u) : 0u;
    st.nnew = 0u; st.nedge = 0u;
    if (p.n >= 3u)
    {
        for (uint i = 0u; i < p.n; i++)
        {
            uint u = p.src[i]; uint v = p.src[(i + 1u) % p.n];
            if (u >= 4u) { st.nnew += 1u; }
            bool uOn = u >= 4u || sg[u] == 0;
            bool vOn = v >= 4u || sg[v] == 0;
            if (uOn && vOn) { st.nedge += 1u; }
        }
    }
    return st;
}

// ---- workgroup helpers (256 threads) ----
groupshared uint   sh_u[256];
groupshared float  sh_f[256];
groupshared uint   sh_u1;
groupshared float  sh_f1;
groupshared float3 sh_v1;
groupshared float3 sh_v2;
groupshared float4 sh_pl;
groupshared uint4  sh_dims;

uint reduce_u(uint v, uint lid)
{
    sh_u[lid] = v;
    GroupMemoryBarrierWithGroupSync();
    for (uint s = 128u; s > 0u; s = s >> 1u)
    {
        if (lid < s) { sh_u[lid] = sh_u[lid] + sh_u[lid + s]; }
        GroupMemoryBarrierWithGroupSync();
    }
    uint r = sh_u[0];
    GroupMemoryBarrierWithGroupSync();
    return r;
}
float reduce_f(float v, uint lid)
{
    sh_f[lid] = v;
    GroupMemoryBarrierWithGroupSync();
    for (uint s = 128u; s > 0u; s = s >> 1u)
    {
        if (lid < s) { sh_f[lid] = sh_f[lid] + sh_f[lid + s]; }
        GroupMemoryBarrierWithGroupSync();
    }
    float r = sh_f[0];
    GroupMemoryBarrierWithGroupSync();
    return r;
}
float reduce_min_f(float v, uint lid)
{
    sh_f[lid] = v;
    GroupMemoryBarrierWithGroupSync();
    for (uint s = 128u; s > 0u; s = s >> 1u)
    {
        if (lid < s) { sh_f[lid] = min(sh_f[lid], sh_f[lid + s]); }
        GroupMemoryBarrierWithGroupSync();
    }
    float r = sh_f[0];
    GroupMemoryBarrierWithGroupSync();
    return r;
}
float reduce_max_f(float v, uint lid)
{
    sh_f[lid] = v;
    GroupMemoryBarrierWithGroupSync();
    for (uint s = 128u; s > 0u; s = s >> 1u)
    {
        if (lid < s) { sh_f[lid] = max(sh_f[lid], sh_f[lid + s]); }
        GroupMemoryBarrierWithGroupSync();
    }
    float r = sh_f[0];
    GroupMemoryBarrierWithGroupSync();
    return r;
}
// argmax with lowest-index tie break; returns index, value in sh_f1
uint argmax_f(float v, uint idx, uint lid)
{
    sh_f[lid] = v; sh_u[lid] = idx;
    GroupMemoryBarrierWithGroupSync();
    for (uint s = 128u; s > 0u; s = s >> 1u)
    {
        if (lid < s)
        {
            float a = sh_f[lid]; float b = sh_f[lid + s];
            uint ia = sh_u[lid]; uint ib = sh_u[lid + s];
            if (b > a || (b == a && ib < ia)) { sh_f[lid] = b; sh_u[lid] = ib; }
        }
        GroupMemoryBarrierWithGroupSync();
    }
    uint r = sh_u[0];
    if (lid == 0u) { sh_f1 = sh_f[0]; }
    GroupMemoryBarrierWithGroupSync();
    return r;
}
struct ScanR { uint prefix; uint total; };
// exclusive prefix sum over the workgroup
ScanR scan_u(uint v, uint lid)
{
    sh_u[lid] = v;
    GroupMemoryBarrierWithGroupSync();
    for (uint off = 1u; off < 256u; off = off << 1u)
    {
        uint t = 0u;
        if (lid >= off) { t = sh_u[lid - off]; }
        GroupMemoryBarrierWithGroupSync();
        sh_u[lid] = sh_u[lid] + t;
        GroupMemoryBarrierWithGroupSync();
    }
    uint incl = sh_u[lid];
    uint total = sh_u[255];
    GroupMemoryBarrierWithGroupSync();
    ScanR r;
    r.prefix = incl - v;
    r.total = total;
    return r;
}
void bbox_reduce(float3 lo, float3 hi, uint lid)
{
    float lx = reduce_min_f(lo.x, lid); float ly = reduce_min_f(lo.y, lid); float lz = reduce_min_f(lo.z, lid);
    float hx = reduce_max_f(hi.x, lid); float hy = reduce_max_f(hi.y, lid); float hz = reduce_max_f(hi.z, lid);
    if (lid == 0u) { sh_v1 = float3(lx, ly, lz); sh_v2 = float3(hx, hy, hz); }
    GroupMemoryBarrierWithGroupSync();
}

// workgroupUniformLoad(&sh_X) expanded as barrier, read, barrier. One helper per
// variable, since passing groupshared variables by reference isn't reliable in Slang.
uint   wul_u1()   { GroupMemoryBarrierWithGroupSync(); uint   r = sh_u1;   GroupMemoryBarrierWithGroupSync(); return r; }
float3 wul_v1()   { GroupMemoryBarrierWithGroupSync(); float3 r = sh_v1;   GroupMemoryBarrierWithGroupSync(); return r; }
float3 wul_v2()   { GroupMemoryBarrierWithGroupSync(); float3 r = sh_v2;   GroupMemoryBarrierWithGroupSync(); return r; }
float4 wul_pl()   { GroupMemoryBarrierWithGroupSync(); float4 r = sh_pl;   GroupMemoryBarrierWithGroupSync(); return r; }
uint4  wul_dims() { GroupMemoryBarrierWithGroupSync(); uint4  r = sh_dims; GroupMemoryBarrierWithGroupSync(); return r; }

// atomicLoad / atomicStore on ctr[], as read-modify-write idioms (HLSL/Slang have no atomic load/store on buffers).
uint ctr_load(uint i)           { uint v; InterlockedOr(ctr[i], 0u, v); return v; }
void ctr_store(uint i, uint v)  { uint prev; InterlockedExchange(ctr[i], v, prev); }