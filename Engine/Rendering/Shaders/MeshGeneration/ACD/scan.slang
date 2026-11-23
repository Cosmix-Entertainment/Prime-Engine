// Faithful 1:1 port of the WGSL `scan` shader.
#include "common.slang"

groupshared uint sc_run[8];
groupshared uint sc_runU[8];

[shader("compute")]
[numthreads(256, 1, 1)]
void scan(uint3 lid3 : SV_GroupThreadID)
{
    uint lid = lid3.x;
    if (lid == 0u)
    {
        sc_run[0] = ctr_load(CTR_V);
        sc_run[1] = ctr_load(CTR_T);
        sc_run[2] = ctr_load(CTR_E);
        sc_run[3] = ctr_load(CTR_S);
    }
    GroupMemoryBarrierWithGroupSync();
    uint nChunks = (P.nJobs + 255u) / 256u;
    for (uint c = 0u; c < nChunks; c++)
    {
        uint j = c * 256u + lid;
        bool inRange = j < P.nJobs;
        Job job = (Job)0;   // WGSL zero-initialises `var job: Job;`
        uint pnv = 0u;
        if (inRange)
        {
            job = jobs[P.jobBase + j];
        }
        uint vNeed = (inRange && job.valid == 1u) ? (3u * (job.cnt[0] + job.cnt[3])) : 0u;
        // leaves of the tree only need vertices (hull) and the volume computed in emit
        bool keepTopo = P.lastLevel == 0u;
        uint tNeed = (inRange && job.valid == 1u && keepTopo) ? (3u * (job.cnt[1] + job.cnt[4])) : 0u;
        uint eNeed = (inRange && job.valid == 1u && keepTopo) ? (job.cnt[2] + job.cnt[5]) : 0u;
        uint sNeed = 0u * pnv;
        // snapshot (uniform after barrier)
        uint base[8];
        for (uint k = 0u; k < 8u; k++) { base[k] = sc_run[k]; }
        ScanR sv = scan_u(vNeed, lid);
        ScanR st = scan_u(tNeed, lid);
        ScanR se = scan_u(eNeed, lid);
        ScanR ss = scan_u(sNeed, lid);
        uint vOff = base[0] + sv.prefix; uint tOff = base[1] + st.prefix;
        uint eOff = base[2] + se.prefix; uint sOff = base[3] + ss.prefix;
        bool valid = inRange && job.valid == 1u;
        if (valid && (vOff + vNeed > P.vCap || tOff + tNeed > P.tCap || eOff + eNeed > P.eCap || sOff + sNeed > P.sCap))
        {
            valid = false;
            ctr_store(CTR_OVERFLOW, 1u);
        }
        if (inRange)
        {
            uint posP = P.partBase + 2u * j;
            uint negP = posP + 1u;
            uint outIdx = P.itemsOutBase + j;
            ItemDesc it = (ItemDesc)0;
            it.flags = 0u;
            it.np = 0u;
            if (valid)
            {
                ItemDesc parent = items[P.itemsInBase + job.parentItem];
                PartDesc pp = parts[job.parentPart];
                jobs[P.jobBase + j].off[0] = vOff;
                jobs[P.jobBase + j].off[1] = tOff;
                jobs[P.jobBase + j].off[2] = eOff;
                jobs[P.jobBase + j].off[3] = vOff + 3u * job.cnt[0];
                jobs[P.jobBase + j].off[4] = keepTopo ? (tOff + 3u * job.cnt[1]) : tOff;
                jobs[P.jobBase + j].off[5] = keepTopo ? (eOff + job.cnt[2]) : eOff;
                PartDesc pd = (PartDesc)0;
                pd.planeIds = pp.planeIds;
                pd.nPlanes = pp.nPlanes;
                if (pd.nPlanes < 4u) { pd.planeIds[pd.nPlanes] = P.jobBase + j; pd.nPlanes += 1u; }
                else { pd.planeIds = uint4(pd.planeIds.y, pd.planeIds.z, pd.planeIds.w, P.jobBase + j); }
                pd.meshVol = 0.0; pd.hullVol = 0.0; pd.flags = 0u; pd.pad0 = 0u; pd.pad1 = 0u;
                PartDesc pos = pd; PartDesc neg = pd;
                pos.vOff = vOff; pos.nv = job.cnt[0]; pos.tOff = tOff; pos.nt = keepTopo ? job.cnt[1] : 0u; pos.eOff = eOff; pos.ne = keepTopo ? job.cnt[2] : 0u;
                neg.vOff = vOff + 3u * job.cnt[0]; neg.nv = job.cnt[3]; neg.tOff = keepTopo ? (tOff + 3u * job.cnt[1]) : tOff; neg.nt = keepTopo ? job.cnt[4] : 0u;
                neg.eOff = keepTopo ? (eOff + job.cnt[2]) : eOff; neg.ne = keepTopo ? job.cnt[5] : 0u;
                // flags bit 1: this part has no stored topology (leaf)
                pos.flags = (!keepTopo) ? 2u : 0u; neg.flags = pos.flags;
                parts[posP] = pos;
                parts[negP] = neg;
                bool bothNonEmpty = job.cnt[0] > 0u && job.cnt[1] > 0u && job.cnt[3] > 0u && job.cnt[4] > 0u;
                it = parent;
                if (parent.np >= 8u)
                {
                    ctr_store(CTR_NPOVER, 1u);
                    it.flags = 0u;
                }
                else if (bothNonEmpty)
                {
                    it.partIds[parent.np - 1u] = posP;
                    it.partIds[parent.np] = negP;
                    it.np = parent.np + 1u;
                    it.flags = 1u;
                    it.parentItem = job.parentItem;
                    it.cutIdx = job.cutIdx;
                    if (parent.nLevels == 0u) { it.initialCut = job.cutIdx; }
                }
                else
                {
                    it.flags = 0u;
                    jobs[P.jobBase + j].valid = 2u;  // empty half: cut discarded
                }
            }
            else
            {
                jobs[P.jobBase + j].valid = 0u;
                PartDesc z = (PartDesc)0;
                parts[posP] = z; parts[negP] = z;
            }
            items[outIdx] = it;
        }
        if (lid == 255u)
        {
            sc_run[0] = base[0] + sv.total; sc_run[1] = base[1] + st.total;
            sc_run[2] = base[2] + se.total; sc_run[3] = base[3] + ss.total;
        }
        GroupMemoryBarrierWithGroupSync();
    }
    if (lid == 0u)
    {
        ctr_store(CTR_V, min(sc_run[0], P.vCap));
        ctr_store(CTR_T, min(sc_run[1], P.tCap));
        ctr_store(CTR_E, min(sc_run[2], P.eCap));
        ctr_store(CTR_S, 0u);  // scratch is per level (reserved by plan)
    }
}