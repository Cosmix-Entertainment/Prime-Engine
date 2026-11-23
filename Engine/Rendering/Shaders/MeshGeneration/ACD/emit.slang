// Faithful 1:1 port of the WGSL `emit` shader.
#include "common.slang"

groupshared uint em_run[8];

[shader("compute")]
[numthreads(256, 1, 1)]
void emit(uint3 wg : SV_GroupID, uint3 lid3 : SV_GroupThreadID)
{
    uint lid = lid3.x;
    uint g = wg_linear(wg);
    if (g >= P.nJobs) { return; }
    uint jobIdx = P.jobBase + g;
    if (lid == 0u) { sh_u1 = jobs[jobIdx].valid; }
    uint valid = wul_u1();
    if (valid != 1u) { return; }
    Job job = jobs[jobIdx];
    PartDesc part = parts[job.parentPart];
    if (lid == 0u) { sh_dims = uint4(part.nv, part.nt, part.ne, 0u); }
    uint4 dims = wul_dims();
    uint unv = dims.x; uint unt = dims.y; uint une = dims.z;
    float4 pl = job.plane;
    float3 cP = plane_point(pl);

    // anchor from the parent's planes plus the new one
    float4 pls[4] = { float4(0.0), float4(0.0), float4(0.0), float4(0.0) };
    uint npl = 0u;
    for (uint k = 0u; k < part.nPlanes; k++) { pls[npl] = planes[part.planeIds[k]]; npl += 1u; }
    if (npl < 4u) { pls[npl] = pl; npl += 1u; }
    else { pls[0] = pls[1]; pls[1] = pls[2]; pls[2] = pls[3]; pls[3] = pl; }   // shift-in of the newest plane
    float3 o = anchor_for(pls, npl);

    uint posV = job.off[0]; uint posT = job.off[1]; uint posE = job.off[2];
    uint negV = job.off[3]; uint negT = job.off[4]; uint negE = job.off[5];
    uint sOff = job.off[6];
    uint posKept = job.cnt[6]; uint negKept = job.cnt[7];

    // 1. vertex remap (flags from plan -> compact indices) + copy members
    if (lid == 0u) { em_run[0] = 0u; em_run[1] = 0u; }
    GroupMemoryBarrierWithGroupSync();
    uint nvChunks = (unv + 255u) / 256u;
    for (uint c = 0u; c < nvChunks; c++)
    {
        uint i = c * 256u + lid;
        uint fp = 0u; uint fn_ = 0u;
        float3 p = float3(0.0);
        if (i < unv) { fp = scratch[sOff + 2u * i]; fn_ = scratch[sOff + 2u * i + 1u]; p = vert(part.vOff, i); }
        uint base0 = em_run[0]; uint base1 = em_run[1];
        ScanR sp = scan_u(fp, lid);
        ScanR sn = scan_u(fn_, lid);
        if (i < unv)
        {
            uint ip = NONE; uint in_ = NONE;
            if (fp == 1u) { ip = base0 + sp.prefix; put_vert(posV, ip, p); }
            if (fn_ == 1u) { in_ = base1 + sn.prefix; put_vert(negV, in_, p); }
            scratch[sOff + 2u * i] = ip; scratch[sOff + 2u * i + 1u] = in_;
        }
        if (lid == 255u) { em_run[0] = base0 + sp.total; em_run[1] = base1 + sn.total; }
        GroupMemoryBarrierWithGroupSync();
    }
    DeviceMemoryBarrierWithGroupSync();   // storageBarrier
    GroupMemoryBarrierWithGroupSync();    // workgroupBarrier

    // 2. triangles
    float fluxPos = 0.0; float fluxNeg = 0.0;
    if (lid == 0u) { for (uint k = 0u; k < 6u; k++) { em_run[k] = 0u; } }
    GroupMemoryBarrierWithGroupSync();
    uint ntChunks = (unt + 255u) / 256u;
    for (uint c = 0u; c < ntChunks; c++)
    {
        uint t = c * 256u + lid;
        uint3 tr = uint3(0u);
        float3 d = float3(0.0);
        int3 sg = int3(0);
        Poly pp = (Poly)0; Poly pn = (Poly)0;
        pp.n = 0u; pn.n = 0u;
        PolyStats sp = (PolyStats)0;
        sp.ntri = 0u; sp.nnew = 0u; sp.nedge = 0u;
        PolyStats sn = sp;
        bool live = false;
        if (t < unt)
        {
            tr = tri(part.tOff, t);
            d = float3(
                dot(pl.xyz, vert(part.vOff, tr.x)) + pl.w,
                dot(pl.xyz, vert(part.vOff, tr.y)) + pl.w,
                dot(pl.xyz, vert(part.vOff, tr.z)) + pl.w);
            sg = int3(vsign(d.x), vsign(d.y), vsign(d.z));
            live = !(sg.x == 0 && sg.y == 0 && sg.z == 0);
            if (live)
            {
                pp = clip_tri(sg, 1); pn = clip_tri(sg, -1);
                sp = poly_stats(pp, sg); sn = poly_stats(pn, sg);
            }
        }
        uint bPT = em_run[0]; uint bNT = em_run[1]; uint bPV = em_run[2]; uint bNV = em_run[3]; uint bPE = em_run[4]; uint bNE = em_run[5];
        ScanR s1 = scan_u(sp.ntri | (sp.nnew << 10u) | (sp.nedge << 20u), lid);
        ScanR s2 = scan_u(sn.ntri | (sn.nnew << 10u) | (sn.nedge << 20u), lid);
        if (live)
        {
            // positions of the triangle corners
            float3 pos3[3];
            pos3[0] = vert(part.vOff, tr.x); pos3[1] = vert(part.vOff, tr.y); pos3[2] = vert(part.vOff, tr.z);
            for (uint side = 0u; side < 2u; side++)
            {
                bool isPos = side == 0u;
                Poly poly = (Poly)0;
                if (isPos) { poly = pp; } else { poly = pn; }
                if (poly.n < 3u) { continue; }
                uint vOff = isPos ? posV : negV;
                uint tOff = isPos ? posT : negT;
                uint eOff = isPos ? posE : negE;
                uint kept = isPos ? posKept : negKept;
                uint pre = isPos ? s1.prefix : s2.prefix;
                uint tBase = (isPos ? bPT : bNT) + (pre & 1023u);
                uint vBase = kept + (isPos ? bPV : bNV) + ((pre >> 10u) & 1023u);
                uint eBase = (isPos ? bPE : bNE) + (pre >> 20u);
                // resolve polygon entries to child vertex indices + positions
                // (only entries [0, poly.n) are ever read, so no zero-init needed)
                uint idx[4];
                float3 pts[4];
                bool onp[4];
                for (uint i = 0u; i < poly.n; i++)
                {
                    uint u = poly.src[i];
                    if (u < 4u)
                    {
                        idx[i] = scratch[sOff + 2u * tr[u] + (isPos ? 0u : 1u)];
                        pts[i] = pos3[u];
                        onp[i] = sg[u] == 0;
                    }
                    else
                    {
                        uint k = u - 4u; uint q = (k + 1u) % 3u;
                        float tt = d[k] / (d[k] - d[q]);
                        float3 x = pos3[k] + tt * (pos3[q] - pos3[k]);
                        put_vert(vOff, vBase, x);
                        idx[i] = vBase; vBase += 1u;
                        pts[i] = x;
                        onp[i] = true;
                    }
                }
                float flux = 0.0;
                for (uint i = 1u; i + 1u < poly.n; i++)
                {
                    put_tri(tOff, tBase, idx[0], idx[i], idx[i + 1u]);
                    tBase += 1u;
                    flux += tri_flux(pts[0], pts[i], pts[i + 1u], o);
                }
                for (uint i = 0u; i < poly.n; i++)
                {
                    uint j = (i + 1u) % poly.n;
                    if (onp[i] && onp[j])
                    {
                        put_edge(eOff, eBase, pts[i], pts[j], jobIdx);
                        eBase += 1u;
                        flux += edge_term(pts[i], pts[j], cP, o);
                    }
                }
                if (isPos) { fluxPos += flux; } else { fluxNeg += flux; }
            }
        }
        if (lid == 255u)
        {
            em_run[0] = bPT + (s1.total & 1023u); em_run[2] = bPV + ((s1.total >> 10u) & 1023u); em_run[4] = bPE + (s1.total >> 20u);
            em_run[1] = bNT + (s2.total & 1023u); em_run[3] = bNV + ((s2.total >> 10u) & 1023u); em_run[5] = bNE + (s2.total >> 20u);
        }
        GroupMemoryBarrierWithGroupSync();
    }

    // 3. clip inherited open edges (planes other than the new one)
    // running edge counts continue from em_run[4], em_run[5]
    uint neChunks = (une + 255u) / 256u;
    for (uint c = 0u; c < neChunks; c++)
    {
        uint e = c * 256u + lid;
        uint cP_ = 0u; uint cN_ = 0u;
        float3 p = float3(0.0); float3 q = float3(0.0); uint pid = 0u;
        float dp = 0.0; float dq = 0.0;
        if (e < une)
        {
            p = edge_p(part.eOff, e); q = edge_q(part.eOff, e); pid = edge_plane(part.eOff, e);
            dp = dot(pl.xyz, p) + pl.w; dq = dot(pl.xyz, q) + pl.w;
            bool sp_ = dp >= 0.0; bool sq_ = dq >= 0.0;
            if (sp_ == sq_) { cP_ = sp_ ? 1u : 0u; cN_ = 1u - cP_; } else { cP_ = 1u; cN_ = 1u; }
        }
        uint bPE = em_run[4]; uint bNE = em_run[5];
        ScanR s1 = scan_u(cP_, lid);
        ScanR s2 = scan_u(cN_, lid);
        if (e < une)
        {
            float3 cE = plane_point(planes[pid]);
            bool sp_ = dp >= 0.0; bool sq_ = dq >= 0.0;
            if (sp_ == sq_)
            {
                if (sp_) { put_edge(posE, bPE + s1.prefix, p, q, pid); fluxPos += edge_term(p, q, cE, o); }
                else { put_edge(negE, bNE + s2.prefix, p, q, pid); fluxNeg += edge_term(p, q, cE, o); }
            }
            else
            {
                float tt = dp / (dp - dq);
                float3 x = p + tt * (q - p);
                if (sp_)
                {
                    put_edge(posE, bPE + s1.prefix, p, x, pid); fluxPos += edge_term(p, x, cE, o);
                    put_edge(negE, bNE + s2.prefix, x, q, pid); fluxNeg += edge_term(x, q, cE, o);
                }
                else
                {
                    put_edge(negE, bNE + s2.prefix, p, x, pid); fluxNeg += edge_term(p, x, cE, o);
                    put_edge(posE, bPE + s1.prefix, x, q, pid); fluxPos += edge_term(x, q, cE, o);
                }
            }
        }
        if (lid == 255u) { em_run[4] = bPE + s1.total; em_run[5] = bNE + s2.total; }
        GroupMemoryBarrierWithGroupSync();
    }

    float vp = reduce_f(fluxPos, lid);
    float vn = reduce_f(fluxNeg, lid);
    if (lid == 0u)
    {
        parts[P.partBase + 2u * g].meshVol = abs(vp);
        parts[P.partBase + 2u * g + 1u].meshVol = abs(vn);
    }
}