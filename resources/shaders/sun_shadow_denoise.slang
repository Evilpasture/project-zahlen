// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

import gpu_push_constants;
import pbr_helpers;
import uniforms;

// Separable 5-tap edge-stopping bilateral filter over Res_SunShadowMask
// (horizontal then vertical, ping-ponging through Res_SunShadowMaskScratch).
//
// Runs directly after sun_shadow_mask.slang inside SunShadowMaskPass so per-pixel
// IGN rotation noise in soft Cascade PCSS penumbras is removed before
// ClusteredLightingPass and strong post-AA RCAS (~0.87 sharpness) can amplify it,
// without softening RCAS or introducing temporal history.
//
// Uses a 5-tap B3-spline kernel [1, 4, 6, 4, 1] / 16 (10 taps total across both
// passes) rather than wider a-trous strides so sharp sub-texel RT contact shadows
// and narrow occluders stay crisp. Pure integer Load()s: no sampler slots.

[vk::push_constant]
SunShadowDenoisePushConstants pc;

Texture2D<float>              inSunShadowMask;
Texture2D<float>              texDepth;
Texture2D<float4>             texNormalRoughness;
ConstantBuffer<FrameUniforms> frame;
RWTexture2D<float>            outSunShadowMask;

[shader("compute")]
[numthreads(8, 8, 1)]
void CSMain(uint3 tid: SV_DispatchThreadID) {
    uint2 maskSize;
    outSunShadowMask.GetDimensions(maskSize.x, maskSize.y);
    if (any(tid.xy >= maskSize))
        return;

    // Match sun_shadow_mask.slang's bailout sentinel (1.0 = unshadowed) whenever
    // the sun is disabled, the pixel is sky, or the surface faces away from the sun.
    if (frame.lightDir.w <= 0.0f) {
        outSunShadowMask[tid.xy] = 1.0f;
        return;
    }

    const int2  pixel       = int2(tid.xy);
    const float centerDepth = texDepth.Load(int3(pixel, 0));
    if (centerDepth >= 1.0f) {
        outSunShadowMask[tid.xy] = 1.0f;
        return;
    }

    const float3 centerN = UnpackNormalOctahedron(texNormalRoughness.Load(int3(pixel, 0)).xy * 2.0f - 1.0f);
    const float3 L_sun   = SafeNormalize(frame.lightDir.xyz, float3(0.0f, 1.0f, 0.0f));
    if (!(dot(centerN, L_sun) > 1e-4f)) {
        outSunShadowMask[tid.xy] = 1.0f;
        return;
    }

    const float2 invRes    = 1.0f / float2(maskSize);
    const float3 centerPos = ReconstructWorldPos((float2(pixel) + 0.5f) * invRes, centerDepth, frame.invViewProj);
    const float  viewDepth = max(abs(mul(frame.unjitteredViewProj, float4(centerPos, 1.0f)).w), 1e-3f);
    // Symmetric tangent-plane tolerance stays 0 along a grazing flat surface
    // while rejecting parallel depth steps (e.g. thin trim over a wall behind it).
    const float planeScale = max(1e-3f, viewDepth * 0.005f);

    static const float kCenterWeight  = 6.0f / 16.0f;
    static const int   kOffsets[4]    = { -2, -1, 1, 2 };
    static const float kTapWeights[4] = { 1.0f / 16.0f, 4.0f / 16.0f, 4.0f / 16.0f, 1.0f / 16.0f };

    float shadowSum = kCenterWeight * inSunShadowMask.Load(int3(pixel, 0));
    float weightSum = kCenterWeight;

    const int2 axis   = int2(pc.stepX, pc.stepY);
    const int2 bounds = int2(maskSize);

    [unroll]
    for (int i = 0; i < 4; ++i) {
        const int2 tap = pixel + axis * kOffsets[i];
        if (any(tap < int2(0, 0)) || any(tap >= bounds))
            continue;

        const float tapDepth = texDepth.Load(int3(tap, 0));
        if (tapDepth >= 1.0f)
            continue;

        const float3 tapN = UnpackNormalOctahedron(texNormalRoughness.Load(int3(tap, 0)).xy * 2.0f - 1.0f);
        // Reject back-facing neighbors so their un-evaluated 1.0 sentinel in
        // sun_shadow_mask.slang never bleeds across smooth shadow terminators.
        if (!(dot(tapN, L_sun) > 1e-4f))
            continue;

        const float3 tapPos    = ReconstructWorldPos((float2(tap) + 0.5f) * invRes, tapDepth, frame.invViewProj);
        const float3 deltaPos  = tapPos - centerPos;
        const float  planeDist = max(abs(dot(deltaPos, centerN)), abs(dot(deltaPos, tapN)));

        float nDot = saturate(dot(centerN, tapN));
        nDot *= nDot; // ^2
        nDot *= nDot; // ^4
        nDot *= nDot; // ^8
        nDot *= nDot; // ^16
        nDot *= nDot; // ^32

        const float w = kTapWeights[i] * exp(-planeDist / planeScale) * nDot;
        shadowSum += w * inSunShadowMask.Load(int3(tap, 0));
        weightSum += w;
    }

    outSunShadowMask[tid.xy] = saturate(shadowSum / weightSum);
}
