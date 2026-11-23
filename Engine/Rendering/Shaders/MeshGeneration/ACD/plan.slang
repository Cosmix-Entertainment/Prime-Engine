// Faithful 1:1 port of the WGSL `plan` shader.
#include "common.slang"

[shader("compute")]
[numthreads(256, 1, 1)]
void plan(uint3 wg : SV_GroupID, uint3 lid3 : SV_GroupThreadID)
{
    uint lid = lid3.x;
    uint g = wg_linear(wg);
    if (g >= P.nJobs) { return; }
    uint itemIdx = g / P.totalWidth;
    uint cut = g % P.totalWidth;
    uint jobIdx = P.jobBase + g;

    if (lid == 0u)
    {
        ItemDesc it = items[P.itemsInBase + itemIdx];
        sh_u1 = (it.flags == 1u && it.np > 0u) ? 1u : 0u;
        jobs[jobIdx].valid = 0u;
        jobs[jobIdx].parentItem = itemIdx;
        jobs[jobIdx].cutIdx = cut;
        for (uint k = 0u; k < 8u; k++) { jobs[jobIdx].cnt[k] = 0u; jobs[jobIdx].off[k] = 0u; }
        planes[jobIdx] = float4(0.0);
    }
    uint itemOk = wul_u1();
    if (itemOk == 0u) { return; }

    ItemDesc it = items[P.itemsInBase + itemIdx];
    uint partId = it.partIds[it.np - 1u];
    PartDesc part = parts[partId];
    if (lid == 0u) { jobs[jobIdx].parentPart = partId; sh_dims = uint4(part.nv, part.nt, part.ne, 0u); }
    uint4 dims = wul_dims();
    uint unv = dims.x; uint unt = dims.y; uint une = dims.z;

    // bounding box
    float3 lo = float3(1e30); float3 hi = float3(-1e30);
    for (uint i = lid; i < unv; i += 256u)
    {
        float3 p = vert(part.vOff, i);
        lo = min(lo, p); hi = max(hi, p);
    }
    bbox_reduce(lo, hi, lid);
    float3 blo = wul_v1();
    float3 bhi = wul_v2();
    float3 ext = bhi - blo;
    float eps = 1e-6;
    float lim = 2.0 * P.minEdgeDist + eps;
    if (ext.x <= lim && ext.y <= lim && ext.z <= lim)
    {
        // too small to cut on every axis: the item becomes a leaf with zero
        // cost for the remaining levels (mirrors la_expand's extra_leaves)
        if (cut == 0u && lid == 0u)
        {
            ItemDesc it2 = items[P.itemsInBase + itemIdx];
            for (uint l = it2.nLevels; l < min(P.totalLevels, 4u); l++) { it2.levelCosts[l] = 0.0; }
            it2.nLevels = min(P.totalLevels, 4u);
            it2.flags = 2u;
            items[P.itemsInBase + itemIdx] = it2;
        }
        return;
    }

    // plane (computed by thread 0, broadcast through workgroup memory so the
    // validity decision is uniform); thread 0 also reserves the scratch
    // region (2 words per parent vertex: side flags, later the remap)
    if (lid == 0u)
    {
        float4 pl0 = float4(0.0);
        uint ok = 1u;
        if (cut >= P.width)
        {
            pl0 = planes[P.edgePlaneBase + it.srcPart * P.edgeStride + (cut - P.width)];
            ok = (dot(pl0.xyz, pl0.xyz) > 0.0) ? 1u : 0u;
        }
        else
        {
            uint cpa = P.width / 3u;
            uint axis = cut / cpa;
            uint slice = cut % cpa;
            float loV = blo[axis] + P.minEdgeDist;
            float hiV = bhi[axis] - P.minEdgeDist;
            if (loV >= hiV) { ok = 0u; }
            float fr = (float(slice) + 1.0) / (float(cpa) + 1.0);   // was `frac`, which shadows an intrinsic
            float pos = loV + fr * (hiV - loV);
            pl0 = float4((axis == 0u) ? 1.0 : 0.0, (axis == 1u) ? 1.0 : 0.0, (axis == 2u) ? 1.0 : 0.0, -pos);
        }
        uint sOff = 0u;
        if (ok == 1u)
        {
            InterlockedAdd(ctr[CTR_S], 2u * unv, sOff);   // atomicAdd: sOff receives the old value
            if (sOff + 2u * unv > P.sCap)
            {
                ok = 0u;
                uint ovPrev;
                InterlockedExchange(ctr[CTR_OVERFLOW], 1u, ovPrev);   // atomicStore
            }
        }
        sh_pl = pl0;
        sh_u1 = ok;
        sh_dims = uint4(sOff, 0u, 0u, 0u);
    }
    uint ok = wul_u1();
    float4 pl = wul_pl();
    uint sOff = wul_dims().x;
    if (ok == 0u) { return; }

    // side flags: scratch[sOff+2v] = referenced by a positive-side polygon,
    // scratch[sOff+2v+1] = by a negative-side polygon (plain 1-stores)
    for (uint i = lid; i < unv; i += 256u) { scratch[sOff + 2u * i] = 0u; scratch[sOff + 2u * i + 1u] = 0u; }
    DeviceMemoryBarrierWithGroupSync();   // storageBarrier
    GroupMemoryBarrierWithGroupSync();    // workgroupBarrier
    uint posT = 0u; uint negT = 0u; uint posNew = 0u; uint negNew = 0u; uint posE = 0u; uint negE = 0u;
    for (uint t = lid; t < unt; t += 256u)
    {
        uint3 tr = tri(part.tOff, t);
        float3 d = float3(
            dot(pl.xyz, vert(part.vOff, tr.x)) + pl.w,
            dot(pl.xyz, vert(part.vOff, tr.y)) + pl.w,
            dot(pl.xyz, vert(part.vOff, tr.z)) + pl.w);
        int3 sg = int3(vsign(d.x), vsign(d.y), vsign(d.z));
        if (sg.x == 0 && sg.y == 0 && sg.z == 0) { continue; }  // coplanar face: dropped
        Poly pp = clip_tri(sg, 1);
        Poly pn = clip_tri(sg, -1);
        PolyStats sp = poly_stats(pp, sg);
        PolyStats sn = poly_stats(pn, sg);
        posT += sp.ntri; posNew += sp.nnew; posE += sp.nedge;
        negT += sn.ntri; negNew += sn.nnew; negE += sn.nedge;
        if (pp.n >= 3u) { for (uint i = 0u; i < pp.n; i++) { uint u = pp.src[i]; if (u < 4u) { scratch[sOff + 2u * tr[u]] = 1u; } } }
        if (pn.n >= 3u) { for (uint i = 0u; i < pn.n; i++) { uint u = pn.src[i]; if (u < 4u) { scratch[sOff + 2u * tr[u] + 1u] = 1u; } } }
    }
    DeviceMemoryBarrierWithGroupSync();   // storageBarrier
    GroupMemoryBarrierWithGroupSync();    // workgroupBarrier
    uint posKept = 0u; uint negKept = 0u;
    for (uint i = lid; i < unv; i += 256u)
    {
        posKept += scratch[sOff + 2u * i];
        negKept += scratch[sOff + 2u * i + 1u];
    }
    for (uint e = lid; e < une; e += 256u)
    {
        float dp = dot(pl.xyz, edge_p(part.eOff, e)) + pl.w;
        float dq = dot(pl.xyz, edge_q(part.eOff, e)) + pl.w;
        bool sp = dp >= 0.0; bool sq = dq >= 0.0;
        if (sp == sq) { if (sp) { posE += 1u; } else { negE += 1u; } }
        else { posE += 1u; negE += 1u; }
    }
    uint rPosKept = reduce_u(posKept, lid);
    uint rNegKept = reduce_u(negKept, lid);
    uint rPosT = reduce_u(posT, lid);
    uint rNegT = reduce_u(negT, lid);
    uint rPosNew = reduce_u(posNew, lid);
    uint rNegNew = reduce_u(negNew, lid);
    uint rPosE = reduce_u(posE, lid);
    uint rNegE = reduce_u(negE, lid);
    if (lid == 0u)
    {
        jobs[jobIdx].plane = pl;
        jobs[jobIdx].valid = 1u;
        jobs[jobIdx].cnt[0] = rPosKept + rPosNew;
        jobs[jobIdx].cnt[1] = rPosT;
        jobs[jobIdx].cnt[2] = rPosE;
        jobs[jobIdx].cnt[3] = rNegKept + rNegNew;
        jobs[jobIdx].cnt[4] = rNegT;
        jobs[jobIdx].cnt[5] = rNegE;
        jobs[jobIdx].cnt[6] = rPosKept;
        jobs[jobIdx].cnt[7] = rNegKept;
        jobs[jobIdx].off[6] = sOff;
        planes[jobIdx] = pl;
    }
}