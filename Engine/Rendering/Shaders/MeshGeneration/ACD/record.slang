// Faithful 1:1 port of the WGSL `record` shader.
#include "common.slang"

[shader("compute")]
[numthreads(256, 1, 1)]
void record(uint3 gid : SV_DispatchThreadID)
{
    uint g = gid.x;
    if (g >= P.nJobs) { return; }
    ItemDesc it = items[P.itemsOutBase + g];
    if (it.flags != 1u) { return; }
    float costs[8] = { 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0 };
    bool bad = false;
    for (uint i = 0u; i < it.np; i++)
    {
        PartDesc pd = parts[it.partIds[i]];
        if (pd.hullVol < 0.0 || (pd.flags & 4u) != 0u) { bad = true; }
        costs[i] = rv_cost(pd.meshVol, pd.hullVol);
    }
    if (bad) { it.flags = 0u; items[P.itemsOutBase + g] = it; return; }
    // insertion sort ascending by rv cost
    for (uint i = 1u; i < it.np; i++)
    {
        float kc = costs[i]; uint kp = it.partIds[i];
        uint j = i;
        while (j > 0u && costs[j - 1u] > kc) { costs[j] = costs[j - 1u]; it.partIds[j] = it.partIds[j - 1u]; j -= 1u; }
        costs[j] = kc; it.partIds[j] = kp;
    }
    if (it.nLevels < 4u) { it.levelCosts[it.nLevels] = costs[it.np - 1u]; it.nLevels += 1u; }
    items[P.itemsOutBase + g] = it;
}