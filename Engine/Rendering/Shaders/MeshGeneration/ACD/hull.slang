// Faithful 1:1 port of the WGSL `hull` shader.
#include "common.slang"

// The WGSL source is a JS template (`const VIS_MAX = ${VIS_MAX}u;`).
// Supply the substituted value at compile time, e.g. -DVIS_MAX_VALUE=1024.
// It must be >= 1024: the seed search reuses h_vis as four 256-entry argmax rows.
#ifndef VIS_MAX_VALUE
#error "VIS_MAX_VALUE must be defined (the value substituted for ${VIS_MAX} in the WGSL template)"
#endif
static const uint VIS_MAX = VIS_MAX_VALUE;

groupshared uint   h_vis[VIS_MAX];          // visible face slots
groupshared uint   h_conn[VIS_MAX / 32u];   // bitmask: visible entry is edge-connected to the seed (atomic)
groupshared uint   h_changed;               // atomic
groupshared uint   h_nvis;                  // atomic
groupshared uint   h_nnew;                  // atomic
groupshared uint   h_nf;                    // face slots used
groupshared uint   h_tmp;
groupshared uint   h_fail;
groupshared uint   h_compacted;
groupshared uint   h_seed[80];
groupshared uint   h_nalive;
groupshared uint   h_ncand;
groupshared float  h_meshVol;
groupshared float2 h_bound;                 // (partial path sum of the parent item, best upper bound of the seed)
groupshared float  h_red_f[1024];           // 4 batched argmax rows for the seed search (indices live in h_vis)

// WGSL atomicStore / atomicOr on workgroup atomics, and workgroupUniformLoad on the h_* variables.
#define GS_STORE_U32(dst, v) do { uint _gs_prev; InterlockedExchange(dst, v, _gs_prev); } while (false)
#define GS_OR_U32(dst, v)    do { uint _gs_prev; InterlockedOr(dst, v, _gs_prev); } while (false)
#define DEFINE_WUL(NAME, TYPE, VAR) TYPE NAME() { GroupMemoryBarrierWithGroupSync(); TYPE r = VAR; GroupMemoryBarrierWithGroupSync(); return r; }
DEFINE_WUL(wul_h_nf,        uint,   h_nf)
DEFINE_WUL(wul_h_nalive,    uint,   h_nalive)
DEFINE_WUL(wul_h_tmp,       uint,   h_tmp)
DEFINE_WUL(wul_h_fail,      uint,   h_fail)
DEFINE_WUL(wul_h_compacted, uint,   h_compacted)
DEFINE_WUL(wul_h_ncand,     uint,   h_ncand)
DEFINE_WUL(wul_h_bound,     float2, h_bound)
DEFINE_WUL(wul_f1,          float,  sh_f1)

static const float3 KDOP_AXES[40] = {
    float3(-0.5786893, 0.7696723, 0.2696723),
    float3(-0.7696723, 0.2696723, 0.5786893),
    float3(-0.2696723, 0.5786893, 0.7696723),
    float3(-0.5773503, 0.5773503, 0.5773503),
    float3(-0.3090170, 0.9363390, 0.1666667),
    float3(0.0000000, 0.7453560, 0.6666667),
    float3(0.3090170, 0.9363390, 0.1666667),
    float3(0.0000000, 0.9341724, 0.3568221),
    float3(-0.3090170, 0.9363390, -0.1666667),
    float3(0.3090170, 0.9363390, -0.1666667),
    float3(0.0000000, 0.7453560, -0.6666667),
    float3(0.0000000, 0.9341724, -0.3568221),
    float3(-0.5786893, 0.7696723, -0.2696723),
    float3(-0.2696723, 0.5786893, -0.7696723),
    float3(-0.7696723, 0.2696723, -0.5786893),
    float3(-0.5773503, 0.5773503, -0.5773503),
    float3(-0.7453560, 0.6666667, 0.0000000),
    float3(-0.9363390, 0.1666667, -0.3090170),
    float3(-0.9363390, 0.1666667, 0.3090170),
    float3(-0.9341724, 0.3568221, 0.0000000),
    float3(0.5786893, 0.7696723, 0.2696723),
    float3(0.2696723, 0.5786893, 0.7696723),
    float3(0.7696723, 0.2696723, 0.5786893),
    float3(0.5773503, 0.5773503, 0.5773503),
    float3(-0.1666667, 0.3090170, 0.9363390),
    float3(-0.6666667, 0.0000000, 0.7453560),
    float3(-0.1666667, -0.3090170, 0.9363390),
    float3(-0.3568221, 0.0000000, 0.9341724),
    float3(-0.9363390, -0.1666667, 0.3090170),
    float3(-0.9363390, -0.1666667, -0.3090170),
    float3(-0.7453560, -0.6666667, 0.0000000),
    float3(-0.9341724, -0.3568221, 0.0000000),
    float3(-0.6666667, 0.0000000, -0.7453560),
    float3(-0.1666667, 0.3090170, -0.9363390),
    float3(-0.1666667, -0.3090170, -0.9363390),
    float3(-0.3568221, 0.0000000, -0.9341724),
    float3(0.2696723, 0.5786893, -0.7696723),
    float3(0.5786893, 0.7696723, -0.2696723),
    float3(0.7696723, 0.2696723, -0.5786893),
    float3(0.5773503, 0.5773503, -0.5773503)
};


// ---- exact orientation predicate ------------------------------------------
// Every part is quantized to an integer grid of 2^21 cells across its bbox,
// so all coordinates are integer-valued f32 below 2^22 and all differences
// are exact. The orientation sign of a point against a face is decided in
// f32 when the value clears a rigorous rounding bound and by a 96-bit
// integer determinant otherwise: the incremental hull then never sees an
// inconsistent predicate, which is what broke it on sliver faces before.

struct I96 { uint l; uint m; uint h; };   // two's complement, 3 limbs

I96 i96_make(uint l, uint m, uint h)
{
    I96 r;
    r.l = l; r.m = m; r.h = h;
    return r;
}

I96 i96_add(I96 a, I96 b)
{
    uint l = a.l + b.l; uint c0 = (l < a.l) ? 1u : 0u;
    uint m1 = a.m + b.m; uint c1a = (m1 < a.m) ? 1u : 0u;
    uint m = m1 + c0; uint c1b = (m < m1) ? 1u : 0u;
    return i96_make(l, m, a.h + b.h + c1a + c1b);
}
I96 i96_neg(I96 a)
{
    uint l = ~a.l + 1u; uint c0 = (l == 0u) ? 1u : 0u;
    uint m = ~a.m + c0; uint c1 = (c0 == 1u && m == 0u) ? 1u : 0u;
    return i96_make(l, m, ~a.h + c1);
}
// exact x*y for |x|,|y| < 2^31
I96 i96_mul32(int x, int y)
{
    uint ux = uint(abs(x)); uint uy = uint(abs(y));
    uint xl = ux & 0xffffu; uint xh = ux >> 16u; uint yl = uy & 0xffffu; uint yh = uy >> 16u;
    uint ll = xl * yl; uint mid = xl * yh + xh * yl; uint hh = xh * yh;
    uint lo = ll + (mid << 16u); uint c = (lo < ll) ? 1u : 0u;
    I96 r = i96_make(lo, hh + (mid >> 16u) + c, 0u);
    if ((x < 0) != (y < 0)) { r = i96_neg(r); }
    return r;
}
// exact a*y for |a| < 2^63, |y| < 2^31 (schoolbook in 16-bit digits, unrolled)
uint2 i96_col(uint p, uint q, uint carry)
{
    // p + q + carry with the overflow count in .y
    uint s1 = p + q; uint c1 = (s1 < p) ? 1u : 0u;
    uint s2 = s1 + carry; uint c2 = (s2 < s1) ? 1u : 0u;
    return uint2(s2, c1 + c2);
}
I96 i96_mul(I96 a, int y)
{
    bool an = (a.h >> 31u) != 0u;
    I96 m = a; if (an) { m = i96_neg(a); }
    uint uy = uint(abs(y));
    uint a0 = m.l & 0xffffu; uint a1 = m.l >> 16u; uint a2 = m.m & 0xffffu; uint a3 = m.m >> 16u;
    uint y0 = uy & 0xffffu; uint y1 = uy >> 16u;
    uint2 r0 = i96_col(a0 * y0, 0u, 0u);
    uint2 r1 = i96_col(a0 * y1, a1 * y0, (r0.x >> 16u) + (r0.y << 16u));
    uint2 r2 = i96_col(a1 * y1, a2 * y0, (r1.x >> 16u) + (r1.y << 16u));
    uint2 r3 = i96_col(a2 * y1, a3 * y0, (r2.x >> 16u) + (r2.y << 16u));
    uint2 r4 = i96_col(a3 * y1, 0u, (r3.x >> 16u) + (r3.y << 16u));
    uint r5 = (r4.x >> 16u) + (r4.y << 16u);
    I96 r = i96_make((r0.x & 0xffffu) | ((r1.x & 0xffffu) << 16u), (r2.x & 0xffffu) | ((r3.x & 0xffffu) << 16u), (r4.x & 0xffffu) | (r5 << 16u));
    if (an != (y < 0)) { r = i96_neg(r); }
    return r;
}
// sign of det[e1; e2; d] for integer vectors with components below 2^23
int orient_exact(int3 e1, int3 e2, int3 d)
{
    I96 cx = i96_add(i96_mul32(e1.y, e2.z), i96_neg(i96_mul32(e1.z, e2.y)));
    I96 cy = i96_add(i96_mul32(e1.z, e2.x), i96_neg(i96_mul32(e1.x, e2.z)));
    I96 cz = i96_add(i96_mul32(e1.x, e2.y), i96_neg(i96_mul32(e1.y, e2.x)));
    I96 det = i96_add(i96_add(i96_mul(cx, d.x), i96_mul(cy, d.y)), i96_mul(cz, d.z));
    if ((det.h >> 31u) != 0u) { return -1; }
    if ((det.l | det.m | det.h) == 0u) { return 0; }
    return 1;
}
// filtered orientation: n = e1 x e2 as stored (f32 of exact integer products)
int orient_filtered(float3 n, float3 e1, float3 e2, float3 d)
{
    float det = dot(n, d);
    float bound = 1e-6 * (abs(e1.x) + abs(e1.y) + abs(e1.z)) * (abs(e2.x) + abs(e2.y) + abs(e2.z)) * (abs(d.x) + abs(d.y) + abs(d.z));
    if (det > bound) { return 1; }
    if (det < -bound) { return -1; }
    return orient_exact(int3(e1), int3(e2), int3(d));
}

struct HullCtx { uint slab; uint fbase; uint fmax; uint vOff; uint nv; float3 qlo; float qs; };

// quantized (integer-valued) coordinates of point i in the part's local grid
float3 qvert(HullCtx ctx, uint i)
{
    return round((vert(ctx.vOff, i) - ctx.qlo) * ctx.qs);
}

// face record: 16 words = ia|alive<<31 ib ic bf | nx ny nz cz | ax ay az bx | by bz cx cy
// (bf = |e1|_1 |e2|_1, the error-bound factor of the f32 orientation test)
static const uint FW = 16u;
static const uint ALIVE = 0x80000000u;
uint3 face_a(HullCtx ctx, uint f)
{
    uint b = ctx.fbase + FW * f;
    return uint3(scratch[b] & 0x7fffffffu, scratch[b + 1u], scratch[b + 2u]);
}
bool face_alive(HullCtx ctx, uint f) { return (scratch[ctx.fbase + FW * f] & ALIVE) != 0u; }
// Evaluate p against face f: a positive value (the f32 plane distance, or a
// tiny positive number when only the exact test could decide) means outside
// (visible); negative means inside, on the plane, or a dead face. The sign
// is always exact; the magnitude is for ranking only.
float face_eval(HullCtx ctx, uint f, float3 p)
{
    uint k = ctx.fbase + FW * f;
    uint w0 = scratch[k];
    if ((w0 & ALIVE) == 0u) { return -1e30; }
    float3 n = float3(asfloat(scratch[k + 4u]), asfloat(scratch[k + 5u]), asfloat(scratch[k + 6u]));
    float3 a = float3(asfloat(scratch[k + 8u]), asfloat(scratch[k + 9u]), asfloat(scratch[k + 10u]));
    float3 d = p - a;
    float det = dot(n, d);
    float bound = 1e-6 * asfloat(scratch[k + 3u]) * (abs(d.x) + abs(d.y) + abs(d.z));
    if (det > bound) { return det / max(length(n), 1e-30); }
    if (det < -bound) { return -1.0; }
    float3 b = float3(asfloat(scratch[k + 11u]), asfloat(scratch[k + 12u]), asfloat(scratch[k + 13u]));
    float3 c = float3(asfloat(scratch[k + 14u]), asfloat(scratch[k + 15u]), asfloat(scratch[k + 7u]));
    int sg = orient_exact(int3(b - a), int3(c - a), int3(d));
    return (sg > 0) ? 1e-30 : -1.0;
}
void face_write(HullCtx ctx, uint f, uint a, uint b, uint c)
{
    float3 pa = qvert(ctx, a); float3 pb = qvert(ctx, b); float3 pc = qvert(ctx, c);
    float3 e1 = pb - pa; float3 e2 = pc - pa;
    float3 n = cross(e1, e2);
    float bf = (abs(e1.x) + abs(e1.y) + abs(e1.z)) * (abs(e2.x) + abs(e2.y) + abs(e2.z));
    uint k = ctx.fbase + FW * f;
    scratch[k] = a | ALIVE; scratch[k + 1u] = b; scratch[k + 2u] = c; scratch[k + 3u] = asuint(bf);
    scratch[k + 4u] = asuint(n.x); scratch[k + 5u] = asuint(n.y); scratch[k + 6u] = asuint(n.z); scratch[k + 7u] = asuint(pc.z);
    scratch[k + 8u] = asuint(pa.x); scratch[k + 9u] = asuint(pa.y); scratch[k + 10u] = asuint(pa.z); scratch[k + 11u] = asuint(pb.x);
    scratch[k + 12u] = asuint(pb.y); scratch[k + 13u] = asuint(pb.z); scratch[k + 14u] = asuint(pc.x); scratch[k + 15u] = asuint(pc.y);
}
void face_kill(HullCtx ctx, uint f) { uint k = ctx.fbase + FW * f; scratch[k] = scratch[k] & 0x7fffffffu; }
bool shares_edge(uint3 f, uint3 g)
{
    // true when some directed edge of f appears reversed in g (adjacent faces)
    for (uint k = 0u; k < 3u; k++)
    {
        uint a = (k == 0u) ? f.x : ((k == 1u) ? f.y : f.z);
        uint b = (k == 0u) ? f.y : ((k == 1u) ? f.z : f.x);
        if ((g.x == b && g.y == a) || (g.y == b && g.z == a) || (g.z == b && g.x == a)) { return true; }
    }
    return false;
}
bool conn_get(uint i)
{
    uint v;
    InterlockedOr(h_conn[i >> 5u], 0u, v);   // atomicLoad
    return (v & (1u << (i & 31u))) != 0u;
}

// Remove dead face slots (uniform control flow; all threads participate).
void hull_compact(HullCtx ctx, uint lid)
{
    uint nf = wul_h_nf();
    uint run = 0u;
    uint nChunks = (nf + 255u) / 256u;
    for (uint c = 0u; c < nChunks; c++)
    {
        uint f = c * 256u + lid;
        uint alive = 0u;
        uint w[16] = { 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u };
        if (f < nf)
        {
            uint k = ctx.fbase + FW * f;
            for (uint j = 0u; j < FW; j++) { w[j] = scratch[k + j]; }
            alive = ((w[0] & ALIVE) != 0u) ? 1u : 0u;
        }
        ScanR s = scan_u(alive, lid);   // includes barriers: reads above complete before writes below
        if (alive == 1u)
        {
            uint k = ctx.fbase + FW * (run + s.prefix);
            for (uint j = 0u; j < FW; j++) { scratch[k + j] = w[j]; }
        }
        run += s.total;
        GroupMemoryBarrierWithGroupSync();
    }
    if (lid == 0u) { h_nf = run; h_compacted = 1u; }
    GroupMemoryBarrierWithGroupSync();
}

// Insert point pIdx into the hull (all threads). The visible faces are
// restricted to the edge-connected component around the most visible face
// (with exact predicates the visible set is connected; the walk is kept as
// a guard), the horizon is the boundary of that component.
void hull_insert(HullCtx ctx, uint pIdx, uint lid)
{
    float3 p = qvert(ctx, pIdx);
    // Compact before collecting visible slots: compaction renumbers slots, so it
    // must never run between the visibility pass and the horizon pass.
    uint nf = wul_h_nf();
    uint nalive = wul_h_nalive();
    if (nf + 3u * VIS_MAX > ctx.fmax || nf > 2u * nalive + 512u)
    {
        hull_compact(ctx, lid);
        nf = wul_h_nf();
    }
    if (lid == 0u) { GS_STORE_U32(h_nvis, 0u); }
    for (uint i = lid; i < VIS_MAX / 32u; i += 256u) { GS_STORE_U32(h_conn[i], 0u); }
    GroupMemoryBarrierWithGroupSync();
    float bestD = -1e30; uint bestK = 0u;
    for (uint f = lid; f < nf; f += 256u)
    {
        float dd = face_eval(ctx, f, p);
        if (dd > 0.0)
        {
            uint k;
            InterlockedAdd(h_nvis, 1u, k);
            if (k < VIS_MAX) { h_vis[k] = f; if (dd > bestD) { bestD = dd; bestK = k; } }
        }
    }
    GroupMemoryBarrierWithGroupSync();
    if (lid == 0u) { uint nv0; InterlockedOr(h_nvis, 0u, nv0); h_tmp = nv0; }
    uint nvis = wul_h_tmp();
    if (nvis == 0u) { return; }
    if (nvis > VIS_MAX)
    {
        if (lid == 0u) { h_fail = 1u; }
        GroupMemoryBarrierWithGroupSync();
        return;
    }
    // seed = most visible face; grow the connected component by label propagation
    uint seedK = argmax_f(bestD, bestK, lid);
    if (lid == 0u) { GS_OR_U32(h_conn[seedK >> 5u], 1u << (seedK & 31u)); }
    GroupMemoryBarrierWithGroupSync();
    while (true)
    {
        if (lid == 0u) { GS_STORE_U32(h_changed, 0u); }
        GroupMemoryBarrierWithGroupSync();
        for (uint i = lid; i < nvis; i += 256u)
        {
            if (conn_get(i)) { continue; }
            uint3 fi = face_a(ctx, h_vis[i]);
            bool hit = false;
            for (uint j = 0u; j < nvis; j++)
            {
                if (j != i && conn_get(j) && shares_edge(fi, face_a(ctx, h_vis[j]))) { hit = true; break; }
            }
            if (hit) { GS_OR_U32(h_conn[i >> 5u], 1u << (i & 31u)); GS_STORE_U32(h_changed, 1u); }
        }
        GroupMemoryBarrierWithGroupSync();
        if (lid == 0u) { uint chv; InterlockedOr(h_changed, 0u, chv); h_tmp = chv; }
        uint ch = wul_h_tmp();
        if (ch == 0u) { break; }
    }
    if (nf + 3u * nvis > ctx.fmax)
    {
        if (lid == 0u) { h_fail = 2u; }
        GroupMemoryBarrierWithGroupSync();
        return;
    }
    if (lid == 0u) { GS_STORE_U32(h_nnew, 0u); }
    GroupMemoryBarrierWithGroupSync();
    for (uint e = lid; e < nvis * 3u; e += 256u)
    {
        uint vi = e / 3u; uint k = e % 3u;
        if (!conn_get(vi)) { continue; }
        uint3 f = face_a(ctx, h_vis[vi]);
        uint a = (k == 0u) ? f.x : ((k == 1u) ? f.y : f.z);
        uint b = (k == 0u) ? f.y : ((k == 1u) ? f.z : f.x);
        bool found = false;
        for (uint j = 0u; j < nvis; j++)
        {
            if (!conn_get(j)) { continue; }
            uint3 g = face_a(ctx, h_vis[j]);
            if ((g.x == b && g.y == a) || (g.y == b && g.z == a) || (g.z == b && g.x == a)) { found = true; break; }
        }
        if (!found)
        {
            uint nnPrev;
            InterlockedAdd(h_nnew, 1u, nnPrev);
            uint slot = nf + nnPrev;
            face_write(ctx, slot, a, b, pIdx);
        }
    }
    uint killed = 0u;
    for (uint vi = lid; vi < nvis; vi += 256u) { if (conn_get(vi)) { face_kill(ctx, h_vis[vi]); killed += 1u; } }
    uint rKilled = reduce_u(killed, lid);
    if (lid == 0u) { uint nn; InterlockedOr(h_nnew, 0u, nn); h_nf = nf + nn; h_nalive = h_nalive + nn - rKilled; }
    GroupMemoryBarrierWithGroupSync();
}

// Farthest-first insertion of the candidate list (point indices in
// scratch[candBase..candBase+ncand)) until no candidate is outside the hull
// or h_fail is set. Returns the number of insertions. Uniform control flow.
uint hull_grow(HullCtx ctx, uint ownerBase, uint distBase, uint candBase, uint ncandIn, uint nfPrevIn, uint maxIter, uint lid)
{
    uint ncand = ncandIn;
    uint nfPrev = nfPrevIn;
    uint sinceCompact = 0u;
    uint nIns = 0u;
    for (uint iter = 0u; iter < maxIter; iter++)
    {
        if (ncand == 0u) { break; }
        // farthest outstanding candidate
        float md = -1.0; uint mi = NONE;
        for (uint k = lid; k < ncand; k += 256u)
        {
            uint i = scratch[candBase + k];
            if (scratch[ownerBase + i] != NONE)
            {
                float dd = asfloat(scratch[distBase + i]);
                if (dd > md) { md = dd; mi = i; }
            }
        }
        uint pick = argmax_f(md, (mi != NONE) ? mi : 0u, lid);
        float pickD = wul_f1();
        if (pickD < 0.0) { break; }
        if (lid == 0u) { h_compacted = 0u; }
        GroupMemoryBarrierWithGroupSync();
        hull_insert(ctx, pick, lid);
        nIns += 1u;
        uint fail = wul_h_fail();
        if (fail != 0u) { break; }
        uint nfNow = wul_h_nf();
        uint compacted = wul_h_compacted();
        if (lid == 0u) { scratch[ownerBase + pick] = NONE; scratch[distBase + pick] = 0u; }
        // redistribute candidates whose owner died (or all after a face compaction)
        for (uint k = lid; k < ncand; k += 256u)
        {
            uint i = scratch[candBase + k];
            uint own = scratch[ownerBase + i];
            if (own == NONE) { continue; }
            if (compacted == 0u && face_alive(ctx, own)) { continue; }
            float3 pt = qvert(ctx, i);
            uint bestF = NONE; float bestD = -1.0;
            uint f0 = (compacted == 1u) ? 0u : nfPrev;
            for (uint f = f0; f < nfNow; f++)
            {
                float dd = face_eval(ctx, f, pt);
                if (dd > 0.0 && dd > bestD) { bestD = dd; bestF = f; }
            }
            scratch[ownerBase + i] = bestF;
            scratch[distBase + i] = asuint((bestF != NONE) ? bestD : 0.0);
        }
        DeviceMemoryBarrierWithGroupSync();   // storageBarrier
        GroupMemoryBarrierWithGroupSync();    // workgroupBarrier
        nfPrev = nfNow;
        // periodically drop interior points from the candidate list
        sinceCompact += 1u;
        if (sinceCompact >= 4u)
        {
            sinceCompact = 0u;
            uint nc = 0u;
            uint cChunks = (ncand + 255u) / 256u;
            for (uint c = 0u; c < cChunks; c++)
            {
                uint k = c * 256u + lid;
                uint keep = 0u; uint i = 0u;
                if (k < ncand) { i = scratch[candBase + k]; keep = (scratch[ownerBase + i] != NONE) ? 1u : 0u; }
                ScanR sc = scan_u(keep, lid);   // barriers inside: reads done before writes
                if (keep == 1u) { scratch[candBase + nc + sc.prefix] = i; }
                nc += sc.total;
                GroupMemoryBarrierWithGroupSync();
            }
            if (lid == 0u) { h_ncand = nc; }
            ncand = wul_h_ncand();
            DeviceMemoryBarrierWithGroupSync();   // storageBarrier
            GroupMemoryBarrierWithGroupSync();    // workgroupBarrier
        }
    }
    return nIns;
}

// volume of the current hull (alive faces) in grid units; uniform control flow
float hull_volume(HullCtx ctx, float3 o, uint lid)
{
    uint nf = wul_h_nf();
    float vol = 0.0;
    for (uint f = lid; f < nf; f += 256u)
    {
        if (face_alive(ctx, f))
        {
            uint3 fa = face_a(ctx, f);
            vol += tri_flux(qvert(ctx, fa.x), qvert(ctx, fa.y), qvert(ctx, fa.z), o);
        }
    }
    return abs(reduce_f(vol, lid));
}

[shader("compute")]
[numthreads(256, 1, 1)]
void hull(uint3 wg : SV_GroupID, uint3 lid3 : SV_GroupThreadID)
{
    uint lid = lid3.x;
    uint g = wg_linear(wg);
    if (g >= P.hullChunkSize) { return; }
    uint partIdx = P.partBase + P.hullChunkBase + g;
    if (P.hullChunkBase + g >= P.nChildParts) { return; }
    if (lid == 0u)
    {
        PartDesc pd = parts[partIdx];
        sh_u1 = (pd.nv >= 4u && (pd.nt > 0u || (pd.flags & 2u) != 0u)) ? 1u : 0u;
        sh_dims = uint4(pd.nv, pd.nt, pd.vOff, 0u);
        h_fail = 0u;
        h_meshVol = pd.meshVol;
    }
    uint ok = wul_u1();
    uint4 dims = wul_dims();
    if (ok == 0u)
    {
        if (lid == 0u) { parts[partIdx].hullVol = 0.0; }
        return;
    }
    PartDesc part = (PartDesc)0;
    part.nv = dims.x; part.nt = dims.y; part.vOff = dims.z;
    HullCtx ctx = (HullCtx)0;
    ctx.slab = P.hullSlabBase + g * P.hullSlabWords;
    ctx.vOff = part.vOff;
    ctx.nv = part.nv;
    uint fb = (2u * part.nv + max(part.nv, 80u) + 7u) & ~7u;   // owner[nv], dist[nv], cand[max(nv, 80)]
    ctx.fbase = ctx.slab + fb;
    ctx.fmax = (P.hullSlabWords > fb) ? ((P.hullSlabWords - fb) / FW) : 0u;
    if (ctx.fmax < 64u)
    {
        if (lid == 0u)
        {
            parts[partIdx].hullVol = -1.0; parts[partIdx].flags = 3u;
            uint hf0; InterlockedAdd(ctr[CTR_HULLFAIL], 1u, hf0);
        }
        return;
    }

    // bbox -> quantization grid (2^21 cells across the largest extent)
    float3 lo = float3(1e30); float3 hi = float3(-1e30);
    for (uint i = lid; i < part.nv; i += 256u) { float3 p = vert(part.vOff, i); lo = min(lo, p); hi = max(hi, p); }
    bbox_reduce(lo, hi, lid);
    float3 blo = wul_v1();
    float3 bhi = wul_v2();
    float3 ext = bhi - blo;
    float scale = max(max(max(ext.x, ext.y), ext.z), 1e-30);
    ctx.qlo = blo;
    ctx.qs = 2097152.0 / scale;
    float cell = scale / 2097152.0;
    float volScale = cell * cell * cell;

    // extremes along 40 icosphere directions (80 seeds): their hull is a tight
    // inner approximation, so few points survive the first assignment pass.
    // Two axes per pass over the points, four argmax reductions at once (max
    // and min per axis); h_vis holds the indices while it is otherwise idle.
    for (uint ps = 0u; ps < 20u; ps++)
    {
        float3 a0 = KDOP_AXES[2u * ps]; float3 a1 = KDOP_AXES[2u * ps + 1u];
        float mx0 = -1e30; float mx1 = -1e30; float mn0 = 1e30; float mn1 = 1e30;
        uint ix0 = 0u; uint ix1 = 0u; uint in0 = 0u; uint in1 = 0u;
        for (uint i = lid; i < part.nv; i += 256u)
        {
            float3 v = qvert(ctx, i);
            float d0 = dot(a0, v); float d1 = dot(a1, v);
            if (d0 > mx0) { mx0 = d0; ix0 = i; }  if (d0 < mn0) { mn0 = d0; in0 = i; }
            if (d1 > mx1) { mx1 = d1; ix1 = i; }  if (d1 < mn1) { mn1 = d1; in1 = i; }
        }
        // rows 2k = max of axis k, 2k+1 = min (stored negated so every row is an argmax)
        h_red_f[lid] = mx0; h_vis[lid] = ix0; h_red_f[256u + lid] = -mn0; h_vis[256u + lid] = in0;
        h_red_f[512u + lid] = mx1; h_vis[512u + lid] = ix1; h_red_f[768u + lid] = -mn1; h_vis[768u + lid] = in1;
        GroupMemoryBarrierWithGroupSync();
        for (uint st = 128u; st > 0u; st = st >> 1u)
        {
            if (lid < st)
            {
                for (uint r = 0u; r < 4u; r++)
                {
                    uint b0 = r * 256u + lid;
                    float a = h_red_f[b0]; float b = h_red_f[b0 + st];
                    uint ia = h_vis[b0]; uint ib = h_vis[b0 + st];
                    if (b > a || (b == a && ib < ia)) { h_red_f[b0] = b; h_vis[b0] = ib; }
                }
            }
            GroupMemoryBarrierWithGroupSync();
        }
        if (lid < 4u) { h_seed[4u * ps + lid] = h_vis[lid * 256u]; }
        GroupMemoryBarrierWithGroupSync();
    }
    if (P.pad4 == 1u) { if (lid == 0u) { parts[partIdx].hullVol = 0.0; } return; }

    // initial simplex from the seeds (lid 0 evaluates the 80 seeds serially,
    // exact tests decide degeneracy)
    if (lid == 0u)
    {
        uint i0 = h_seed[1]; uint i1 = h_seed[0];
        float3 p0 = qvert(ctx, i0); float3 p1 = qvert(ctx, i1);
        uint i2 = NONE; float best = 0.0;
        float3 d01 = p1 - p0;
        for (uint k = 0u; k < 80u; k++)
        {
            float3 c = cross(d01, qvert(ctx, h_seed[k]) - p0);
            float v = dot(c, c);
            if (v > best) { best = v; i2 = h_seed[k]; }
        }
        uint i3 = NONE;
        if (i2 != NONE)
        {
            float3 p2 = qvert(ctx, i2);
            float3 e2 = p2 - p0;
            float3 n = cross(d01, e2);
            float bd = 0.0; int bs = 0;
            for (uint k = 0u; k < 80u; k++)
            {
                float3 dk = qvert(ctx, h_seed[k]) - p0;
                float v = abs(dot(n, dk));
                if (v > bd)
                {
                    int sgn = orient_filtered(n, d01, e2, dk);
                    if (sgn != 0) { bd = v; i3 = h_seed[k]; bs = sgn; }
                }
            }
            if (i3 != NONE)
            {
                uint a = i0; uint b = i1; uint c = i2;
                if (bs > 0) { b = i2; c = i1; }
                face_write(ctx, 0u, a, b, c);
                face_write(ctx, 1u, a, i3, b);
                face_write(ctx, 2u, b, i3, c);
                face_write(ctx, 3u, c, i3, a);
                h_nf = 4u; h_nalive = 4u;
                sh_v1 = (qvert(ctx, a) + qvert(ctx, b) + qvert(ctx, c) + qvert(ctx, i3)) * 0.25;
                h_tmp = 1u;
            }
            else { h_tmp = 0u; }
        }
        else { h_tmp = 0u; }
    }
    uint simplexOk = wul_h_tmp();
    if (simplexOk == 0u)
    {
        if (lid == 0u) { parts[partIdx].hullVol = 0.0; }
        return;
    }
    float3 o = wul_v1();

    // Quickhull proper, in two rounds: first over the 80 seeds (their hull is
    // a tight inner approximation), then over every point still outside it.
    // Every insertion takes the globally farthest candidate.
    uint ownerBase = ctx.slab;
    uint distBase = ctx.slab + part.nv;
    uint candBase = ctx.slab + 2u * part.nv;
    if (lid < 80u)
    {
        uint i = h_seed[lid];
        float3 pt = qvert(ctx, i);
        uint bestF = NONE; float bestD = -1.0;
        for (uint f = 0u; f < 4u; f++)
        {
            float dd = face_eval(ctx, f, pt);
            if (dd > 0.0 && dd > bestD) { bestD = dd; bestF = f; }
        }
        scratch[ownerBase + i] = bestF;
        scratch[distBase + i] = asuint((bestF != NONE) ? bestD : 0.0);
        scratch[candBase + lid] = i;
    }
    DeviceMemoryBarrierWithGroupSync();   // storageBarrier
    GroupMemoryBarrierWithGroupSync();    // workgroupBarrier
    uint nIns = hull_grow(ctx, ownerBase, distBase, candBase, 80u, 4u, 80u, lid);
    uint fail0 = wul_h_fail();
    uint nfPrev = wul_h_nf();
    // Branch-and-bound at the last tree level (port of la_hull's rough-hull
    // pruning): the rough hull is inside the exact one, so its rv is a lower
    // bound on this child's level cost. If the parent path's partial sum plus
    // that bound already exceeds the best completed-path upper bound of the
    // seed (parent-level items, assuming no level gets worse than the current
    // worst part), the exact hull cannot matter: record the bound and stop.
    if (P.lastLevel == 1u && P.level > 0u && P.nSeeds > 0u && P.exportStride == 0u && fail0 == 0u)
    {
        if (lid == 0u)
        {
            uint job = (P.hullChunkBase + g) / 2u;
            Job jb = jobs[P.jobBase + job];
            ItemDesc pit = items[P.itemsInBase + jb.parentItem];
            float ssum = 0.0;
            for (uint l = 0u; l < pit.nLevels; l++) { ssum += pit.levelCosts[l]; }
            sh_dims = uint4(pit.srcPart, pit.nLevels, 0u, 0u);
            sh_f1 = ssum;
        }
        uint4 pinfo = wul_dims();
        float partial = wul_f1();
        uint perSeed = P.nItemsIn / P.nSeeds;
        float ubMin = 1e30;
        for (uint i = lid; i < perSeed; i += 256u)
        {
            ItemDesc it = items[P.itemsInBase + pinfo.x * perSeed + i];
            if (it.flags == 1u && it.nLevels > 0u)
            {
                float ps = 0.0;
                for (uint l = 0u; l < it.nLevels; l++) { ps += it.levelCosts[l]; }
                float ub = ps + it.levelCosts[it.nLevels - 1u] * float(P.totalLevels - it.nLevels);
                ubMin = min(ubMin, ub);
            }
        }
        float ub = reduce_min_f(ubMin, lid);
        float vRough = hull_volume(ctx, o, lid) * volScale;
        if (lid == 0u) { h_bound = float2(partial + rv_cost(h_meshVol, vRough), ub); }
        float2 bnd = wul_h_bound();
        if (bnd.x > bnd.y)
        {
            if (lid == 0u)
            {
                parts[partIdx].hullVol = vRough; parts[partIdx].flags = parts[partIdx].flags | 4u;
                uint pr0; InterlockedAdd(ctr[CTR_PRUNED], 1u, pr0);
            }
            return;
        }
    }
    // assignment of every point against the rough hull; candidates = points outside
    uint ncand = 0u;
    uint nvChunks = (part.nv + 255u) / 256u;
    for (uint c = 0u; c < nvChunks; c++)
    {
        uint i = c * 256u + lid;
        uint outside = 0u;
        if (i < part.nv && fail0 == 0u)
        {
            float3 pt = qvert(ctx, i);
            uint bestF = NONE; float bestD = -1.0;
            for (uint f = 0u; f < nfPrev; f++)
            {
                float dd = face_eval(ctx, f, pt);
                if (dd > 0.0 && dd > bestD) { bestD = dd; bestF = f; }
            }
            scratch[ownerBase + i] = bestF;
            scratch[distBase + i] = asuint((bestF != NONE) ? bestD : 0.0);
            outside = (bestF != NONE) ? 1u : 0u;
        }
        ScanR sc = scan_u(outside, lid);
        if (outside == 1u) { scratch[candBase + ncand + sc.prefix] = i; }
        ncand += sc.total;
        GroupMemoryBarrierWithGroupSync();
    }
    if (lid == 0u) { h_ncand = ncand; if (P.exportStride == 0u) { parts[partIdx].pad0 = ncand; } }
    ncand = wul_h_ncand();
    DeviceMemoryBarrierWithGroupSync();   // storageBarrier
    GroupMemoryBarrierWithGroupSync();    // workgroupBarrier
    uint maxIter = (P.pad4 == 2u || P.pad4 == 3u || fail0 != 0u) ? 0u : part.nv;
    nIns += hull_grow(ctx, ownerBase, distBase, candBase, ncand, nfPrev, maxIter, lid);
    uint fail = wul_h_fail();
    if (fail != 0u)
    {
        if (lid == 0u)
        {
            parts[partIdx].hullVol = -1.0; parts[partIdx].flags = fail;
            uint hf1; InterlockedAdd(ctr[CTR_HULLFAIL], 1u, hf1);
        }
        return;
    }
    // volume over alive faces (local grid units, then scaled back)
    float total = hull_volume(ctx, o, lid);
    uint nf = wul_h_nf();
    if (lid == 0u) { parts[partIdx].hullVol = total * volScale; parts[partIdx].pad1 = nIns; }
    // optional export of the alive faces (hull mesh) into the triangle pool
    if (P.exportStride != 0u)
    {
        uint run = 0u;
        uint nChunks = (nf + 255u) / 256u;
        uint base = P.tBase + P.exportBase + (P.hullChunkBase + g) * P.exportStride;   // global index: chunks share the export region
        for (uint c = 0u; c < nChunks; c++)
        {
            uint f = c * 256u + lid;
            uint alive = 0u;
            uint3 fa = uint3(0u);
            if (f < nf && face_alive(ctx, f)) { alive = 1u; fa = face_a(ctx, f); }
            ScanR sc = scan_u(alive, lid);
            if (alive == 1u && 3u * (run + sc.prefix) + 3u <= P.exportStride)
            {
                uint k = base + 3u * (run + sc.prefix);
                pool[k] = fa.x; pool[k + 1u] = fa.y; pool[k + 2u] = fa.z;
            }
            run += sc.total;
            GroupMemoryBarrierWithGroupSync();
        }
        if (lid == 0u)
        {
            parts[partIdx].pad0 = min(run, P.exportStride / 3u);
            if (P.nJobs != 0u)
            {
                // descriptor of the hull as a mesh (verts of the part, exported faces),
                // read by a Hausdorff pass encoded in the same submission
                PartDesc hd = (PartDesc)0;
                hd.vOff = part.vOff; hd.nv = part.nv; hd.tOff = P.exportBase + (P.hullChunkBase + g) * P.exportStride; hd.nt = min(run, P.exportStride / 3u);
                hd.eOff = 0u; hd.ne = 0u; hd.meshVol = 0.0; hd.hullVol = total * volScale;
                hd.planeIds = uint4(NONE); hd.nPlanes = 0u; hd.flags = 2u; hd.pad0 = 0u; hd.pad1 = 0u;
                parts[partIdx + P.nJobs] = hd;
            }
        }
    }
}