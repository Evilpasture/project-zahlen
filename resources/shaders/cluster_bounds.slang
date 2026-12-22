
import cluster_grid;
import cluster_math;
import gpu_push_constants;

namespace Dispatch {
    [[vk::constant_id(1000)]] const uint SizeX = Cluster.Width;
    [[vk::constant_id(1001)]] const uint SizeY = Cluster.Height;
    [[vk::constant_id(1002)]] const uint SizeZ = Cluster.Depth;
}

RWStructuredBuffer<ClusterBounds> out_Bounds;

[vk::push_constant]
ClusterBoundsPushConstants pc;

bool TryUnprojectView(float4 coord, out float3 outPos) {
    float4 res = mul(pc.invProj, coord);
    if (!isfinite(res.w) || abs(res.w) <= 1e-8f) {
        outPos = float3(0.0f, 0.0f, 0.0f);
        return false;
    }
    outPos = (res / res.w).xyz;
    return all(isfinite(outPos));
}

[numthreads(Cluster.Width, Cluster.Height, 1)]
void CSMain(uint3 tid: SV_DispatchThreadID) {
    if (tid.x >= Dispatch.SizeX || tid.y >= Dispatch.SizeY || tid.z >= Dispatch.SizeZ)
        return;

    // Defense-in-depth against degenerate push data: NaN corners passed into
    // min(1e30, NaN) / max(-1e30, NaN) produce finite inverted AABBs that
    // reject every light in SphereAABB.
    float n = pc.nearZ;
    float f = pc.farZ;
    if (!(n > 0.0f && f > n && isfinite(n) && isfinite(f)))
        return;

    uint cIdx = ClusterIndex(tid.x, tid.y, tid.z);

    float2 ts = float2(2.0f / float(Cluster.Width), 2.0f / float(Cluster.Height));

    float4 ndc[4] = { float4(-1.0f + tid.x * ts.x, -1.0f + tid.y * ts.y, 0.0f, 1.0f), float4(-1.0f + (tid.x + 1) * ts.x, -1.0f + tid.y * ts.y, 0.0f, 1.0f),
                      float4(-1.0f + (tid.x + 1) * ts.x, -1.0f + (tid.y + 1) * ts.y, 0.0f, 1.0f),
                      float4(-1.0f + tid.x * ts.x, -1.0f + (tid.y + 1) * ts.y, 0.0f, 1.0f) };

    float3 pNear[4];
    float3 pFar[4];
    for (int i = 0; i < 4; ++i) {
        if (!TryUnprojectView(float4(ndc[i].xy, 0.0f, 1.0f), pNear[i]) ||
            !TryUnprojectView(float4(ndc[i].xy, 1.0f, 1.0f), pFar[i])) {
            return;
        }
    }

    float sNear = ClusterSliceNearWith(n, f, tid.z);
    float sFar  = ClusterSliceFarWith(n, f, tid.z);

    float tNear = (sNear - n) / (f - n);
    float tFar  = (sFar - n) / (f - n);

    float3 pMin = float3(1e30f, 1e30f, 1e30f);
    float3 pMax = float3(-1e30f, -1e30f, -1e30f);
    for (int j = 0; j < 4; ++j) {
        float3 ptNear = lerp(pNear[j], pFar[j], tNear);
        float3 ptFar  = lerp(pNear[j], pFar[j], tFar);
        pMin          = min(pMin, min(ptNear, ptFar));
        pMax          = max(pMax, max(ptNear, ptFar));
    }

    if (!all(isfinite(pMin)) || !all(isfinite(pMax)) || any(pMin > pMax))
        return;

    out_Bounds[cIdx].minPoint = float4(pMin, 1.0f);
    out_Bounds[cIdx].maxPoint = float4(pMax, 1.0f);
}
