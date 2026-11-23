// Faithful 1:1 port of the WGSL `evaluate` shader.
#include "common.slang"

groupshared float ev_f[256];
groupshared uint  ev_u[256];
groupshared uint  ev_found;

// workgroupUniformLoad(&ev_found): barrier, read, barrier
uint wul_ev_found() { GroupMemoryBarrierWithGroupSync(); uint r = ev_found; GroupMemoryBarrierWithGroupSync(); return r; }

uint4 ev_u4(uint i) { return asuint(planes[i]); }

// (min cost, lowest cut) reduction
uint2 ev_argmin(float c, uint cut, uint lid)
{
    ev_f[lid] = c; ev_u[lid] = cut;
    GroupMemoryBarrierWithGroupSync();
    for (uint st = 128u; st > 0u; st = st >> 1u)
    {
        if (lid < st)
        {
            float a = ev_f[lid]; float b = ev_f[lid + st];
            uint ia = ev_u[lid]; uint ib = ev_u[lid + st];
            if (b < a || (b == a && ib < ia)) { ev_f[lid] = b; ev_u[lid] = ib; }
        }
        GroupMemoryBarrierWithGroupSync();
    }
    uint2 r = uint2(ev_u[0], asuint(ev_f[0]));
    GroupMemoryBarrierWithGroupSync();
    return r;
}

[shader("compute")]
[numthreads(256, 1, 1)]
void evaluate(uint3 wg : SV_GroupID, uint3 lid3 : SV_GroupThreadID)
{
    uint lid = lid3.x;
    uint s = wg.x;
    if (s >= P.nSeeds) { return; }
    uint sb = P.hullChunkBase;
    uint hb = sb + P.nChildParts;   // header of this run's level layout (tree or probe round)
    uint4 hdr = ev_u4(hb);
    uint depth = hdr.x; uint w0t = hdr.z; uint nProbes = hdr.w;
    float bestC = 1e30; uint bestCut = NONE;
    for (uint l = 0u; l < depth; l++)
    {
        uint4 lh = ev_u4(hb + 1u + l);
        uint perSeed = lh.y / P.nSeeds;
        uint wantFlag = (l == depth - 1u) ? 1u : 2u;
        for (uint i = lid; i < perSeed; i += 256u)
        {
            ItemDesc it = items[lh.x + s * perSeed + i];
            if (it.flags != wantFlag || it.nLevels == 0u || it.initialCut == NONE) { continue; }
            float sum = 0.0;
            for (uint k = 0u; k < it.nLevels; k++) { sum += it.levelCosts[k]; }
            float c = sum / float(it.nLevels);
            if (c < bestC || (c == bestC && it.initialCut < bestCut)) { bestC = c; bestCut = it.initialCut; }
        }
    }
    uint2 r = ev_argmin(bestC, bestCut, lid);
    if (lid == 0u) { ev_found = (r.x != NONE) ? 1u : 0u; }
    uint found = wul_ev_found();
    if (found == 0u)
    {
        // greedy fallback on the level-0 costs
        uint4 lh = ev_u4(hb + 1u);
        uint perSeed = lh.y / P.nSeeds;
        bestC = 1e30; bestCut = NONE;
        for (uint i = lid; i < perSeed; i += 256u)
        {
            ItemDesc it = items[lh.x + s * perSeed + i];
            if (it.flags == 1u && it.nLevels >= 1u && it.initialCut != NONE)
            {
                float c = it.levelCosts[0];
                if (c < bestC || (c == bestC && it.initialCut < bestCut)) { bestC = c; bestCut = it.initialCut; }
            }
        }
        r = ev_argmin(bestC, bestCut, lid);
    }
    if (lid != 0u) { return; }
    uint cut = r.x;
    float cost = asfloat(r.y);
    uint st = sb + 16u + 4u * s;
    float4 plane = planes[st];
    float4 s1 = planes[st + 1u];
    float halfW = s1.y;   // was `half`, which is a type name in HLSL/Slang
    bool valid = (asuint(s1.w) & 1u) != 0u;
    if (P.hullSlabWords == 0u)
    {
        // after the tree: take the best cut as is
        valid = cut != NONE;
        if (valid) { plane = planes[P.jobBase + s * w0t + cut]; }
        s1 = float4(valid ? cost : 1e30, halfW, asfloat(cut), asfloat(valid ? 1u : 0u));
        halfW = planes[st + 2u].x;
    }
    else
    {
        // after a probe round: accept an improvement only
        if (cut != NONE && cost < s1.x - 1e-7)
        {
            plane = planes[P.jobBase + s * w0t + cut];
            s1 = float4(cost, s1.y, asfloat(cut), s1.w);
        }
        halfW = (nProbes > 1u) ? (2.0 * halfW / float(nProbes - 1u)) : 0.0;
    }
    s1.y = halfW;
    planes[st] = plane;
    planes[st + 1u] = s1;
    // probe planes for the next round
    for (uint i = 0u; i < nProbes; i++)
    {
        float4 pp = float4(0.0);
        if (valid && halfW > 0.0 && nProbes > 1u)
        {
            float off = halfW * ((2.0 * float(i)) / float(nProbes - 1u) - 1.0);
            pp = float4(plane.xyz, plane.w - off);
        }
        planes[P.edgePlaneBase + s * P.edgeStride + i] = pp;
    }
}