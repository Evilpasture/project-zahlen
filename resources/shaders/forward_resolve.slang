// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

// Resolves the per-pixel linked list (A-buffer) produced by ForwardTransparentCapture.
//
// Two high-quality paths selected dynamically by ray tracing mode:
//   * Raster path (pc.enableRT == 0 or DISABLE_RTR): exact per-pixel back-to-front
//     compositing of up to kMaxResolvedLayers nearest fragments with RGB optical
//     transmittance, energy-conserving Fresnel reflections, direct sun + clustered
//     punctual highlights, and depth-guarded mipmapped refraction against the
//     opaque scene copy (Res_TransLighting).
//   * RT path (!DISABLE_RTR && pc.enableRT != 0): composites any front alpha-blend
//     layers over the primary transmissive surface, then traces a real 1-ray BVH
//     reflection (screen-cache validated or textured PBR hit with RT sun shadow
//     and punctual shadow atlas) plus multi-bounce transmission/refraction through
//     kRayMaskWorld | kRayMaskTransparent with Snell's law, Total Internal Reflection,
//     thin-walled vs solid Beer-Lambert volume absorption, and alpha-mask cutouts.

import common;
import forward_oit;
import gpu_push_constants;
import instance_data;
import pbr_helpers;
import rcgi_common;
import uniforms;

[vk::push_constant]
ForwardResolvePushConstants pc;

// Set 0 pass-local bindings (GlobalSceneRegistry `scene` occupies Set 1).
Texture2D<float>                texDepth;
Texture2D<float4>               texTransLighting;
RWTexture2D<float4>             outHdrColor;
Texture2D<float>                shadowAtlas;
StructuredBuffer<ShadowTile>    shadowTiles;
SamplerState                    pointSampler;
SamplerComparisonState          shadowSampler;

#ifndef DISABLE_RTR
RaytracingAccelerationStructure tlas;
Texture2D<float4>               texRcgiProbes;
Texture2D<float4>               texRcgiCascade0;
#endif

static const float kPi = 3.14159265f;

[ForceInline]
float2 TransformMaterialUV(InstanceData inst, float2 uv0, float2 uv1, uint slot) {
    float4 row0 = inst.uvRow0[slot];
    float4 row1 = inst.uvRow1[slot];
    float2 uv   = row1.w == 1.0f ? uv1 : (row1.w == 0.0f ? uv0 : float2(0.0f));
    return float2(dot(row0.xy, uv) + row0.z, dot(row1.xy, uv) + row1.z);
}

[ForceInline]
float4 SampleMaterialTextureLevel0(InstanceData inst, uint texIndex, float2 uv0, float2 uv1, uint slot) {
    uint2  codes  = uint2(inst.samplerCodes0, inst.samplerCodes1);
    uint   packed = slot < 8u ? codes.x : codes.y;
    uint   code   = (packed >> ((slot & 7u) * 4u)) & 0xFu;
    return scene.globalTextures[NonUniformResourceIndex(texIndex)].SampleLevel(
        scene.materialSamplers[NonUniformResourceIndex(min(code, 8u))],
        TransformMaterialUV(inst, uv0, uv1, slot),
        0.0f
    );
}

#ifndef DISABLE_RTR

struct ForwardRayHitSurface {
    float3 worldPos;
    float3 geomNormal;
    float3 shadingNormal;
    float4 baseColor;
    float3 emissive;
    float  metallic;
    float  roughness;
    float  transmission;
    float  ior;
    float  volumeThicknessM;
    uint   alphaMode;
    float  alphaCutoff;
    bool   isFrontFace;
    bool   isUnlit;
    bool   hasAmbientCube;
    bool   isTransparentClass;
    uint   instanceIndex;
};

ForwardRayHitSurface FetchForwardHitSurface(uint instanceIdx, uint primIdx, float2 bary, float3 rayOrigin, float3 rayDir, float hitT) {
    ForwardRayHitSurface s = (ForwardRayHitSurface) 0;
    InstanceData inst = scene.g_instances[instanceIdx];

    float3 geomNormal    = -rayDir;
    float3 shadingNormal = geomNormal;
    float4 vertexColor   = float4(1.0f);
    float2 uv0           = float2(0.0f);
    float2 uv1           = float2(0.0f);
    bool   isFrontFace   = true;

    if (inst.posAddress != 0) {
        uint i0 = inst.fetchIndex(primIdx * 3u + 0u);
        uint i1 = inst.fetchIndex(primIdx * 3u + 1u);
        uint i2 = inst.fetchIndex(primIdx * 3u + 2u);

        float3 w  = float3(1.0f - bary.x - bary.y, bary.x, bary.y);
        float3 p0 = mul(inst.world, float4(inst.fetchPosition(i0), 1.0f)).xyz;
        float3 p1 = mul(inst.world, float4(inst.fetchPosition(i1), 1.0f)).xyz;
        float3 p2 = mul(inst.world, float4(inst.fetchPosition(i2), 1.0f)).xyz;

        float3 faceCross = cross(p1 - p0, p2 - p0);
        geomNormal       = SafeNormalize(faceCross, -rayDir);
        isFrontFace      = dot(geomNormal, rayDir) <= 0.0f;
        if (!isFrontFace) {
            geomNormal = -geomNormal;
        }
        shadingNormal = geomNormal;

        if (inst.tangentFrameAddress != 0) {
            float3 n0    = inst.fetchTangentFrame(i0).unpackedNormal.xyz;
            float3 n1    = inst.fetchTangentFrame(i1).unpackedNormal.xyz;
            float3 n2    = inst.fetchTangentFrame(i2).unpackedNormal.xyz;
            float3 local = n0 * w.x + n1 * w.y + n2 * w.z;
            shadingNormal = SafeNormalize(mul((float3x3) inst.world, local), geomNormal);
            if (dot(shadingNormal, geomNormal) < 0.0f) {
                shadingNormal = -shadingNormal;
            }
        }

        if (inst.surfaceAddress != 0) {
            VertexSurface v0 = inst.fetchSurface(i0);
            VertexSurface v1 = inst.fetchSurface(i1);
            VertexSurface v2 = inst.fetchSurface(i2);
            uv0         = v0.unpackedUV * w.x + v1.unpackedUV * w.y + v2.unpackedUV * w.z;
            uv1         = v0.unpackedUV1 * w.x + v1.unpackedUV1 * w.y + v2.unpackedUV1 * w.z;
            vertexColor = v0.unpackedColor * w.x + v1.unpackedColor * w.y + v2.unpackedColor * w.z;
        }
    }

    uint albedoIdx   = inst.texIndices0 & 0xFFFFu;
    uint pbrIdx      = inst.texIndices1 & 0xFFFFu;
    uint emissiveIdx = (inst.texIndices1 >> 16) & 0xFFFFu;

    float4 albedo   = SampleMaterialTextureLevel0(inst, albedoIdx, uv0, uv1, kSamplerAlbedo) * inst.baseColorFactor * vertexColor;
    float4 pbr      = SampleMaterialTextureLevel0(inst, pbrIdx, uv0, uv1, kSamplerPbr);
    float3 emissive = SampleMaterialTextureLevel0(inst, emissiveIdx, uv0, uv1, kSamplerEmissive).rgb * inst.emissiveFactor.rgb;

    float transmission = inst.isUnlit ? 0.0f : saturate(inst.transmissionValue);
    if (transmission > 0.0f && inst.transmissionTexIndex != 0xFFFFu) {
        transmission *= SampleMaterialTextureLevel0(inst, inst.transmissionTexIndex, uv0, uv1, kSamplerTransmission).r;
    }

    float thickness = max(inst.transmissionThicknessM, 0.0f);
    uint  thickTex  = (inst._paddingCenter >> 16) & 0xFFFFu;
    if (thickness > 0.0f && thickTex != 0xFFFFu) {
        thickness *= SampleMaterialTextureLevel0(inst, thickTex, uv0, uv1, kSamplerVolumeThickness).g;
    }

    s.worldPos           = rayOrigin + rayDir * hitT;
    s.geomNormal         = geomNormal;
    s.shadingNormal      = shadingNormal;
    s.baseColor          = float4(saturate(albedo.rgb), saturate(albedo.a));
    s.emissive           = max(emissive, float3(0.0f));
    s.metallic           = saturate((pbrIdx == 0u ? 1.0f : pbr.b) * inst.metallicFactor);
    s.roughness          = max((pbrIdx == 0u ? 1.0f : pbr.g) * inst.roughnessFactor, 0.001f);
    s.transmission       = transmission;
    s.ior                = max(inst.transmissionIor, 1.0f);
    s.volumeThicknessM   = thickness;
    s.alphaMode          = inst.flags & 0xFFu;
    s.alphaCutoff        = inst.alphaCutoff;
    s.isFrontFace        = isFrontFace;
    s.isUnlit            = inst.isUnlit;
    s.hasAmbientCube     = inst.hasAmbientCube;
    s.isTransparentClass = (s.alphaMode == 2u) || ((inst.flags & kInstanceFlagTransmission) != 0u);
    s.instanceIndex      = instanceIdx;
    return s;
}

float3 SampleEnvOrSkybox(float3 worldPos, float3 dir, float roughness, bool checkSkyboxLayer) {
    if (checkSkyboxLayer) {
        RayDesc skyRay;
        skyRay.Origin    = worldPos;
        skyRay.Direction = dir;
        skyRay.TMin      = 0.05f;
        skyRay.TMax      = 10000.0f;

        RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES | RAY_FLAG_FORCE_OPAQUE> sq;
        sq.TraceRayInline(tlas, RAY_FLAG_NONE, kRayMaskSkyboxLayer, skyRay);
        while (sq.Proceed()) {
        }
        if (sq.CommittedStatus() == COMMITTED_TRIANGLE_HIT) {
            ForwardRayHitSurface skyHit = FetchForwardHitSurface(
                sq.CommittedInstanceID(), sq.CommittedPrimitiveIndex(), sq.CommittedTriangleBarycentrics(),
                skyRay.Origin, skyRay.Direction, sq.CommittedRayT()
            );
            return min(skyHit.baseColor.rgb + skyHit.emissive, float3(32768.0f));
        }
    }

    float3 envDir = BoxParallaxEnvDir(worldPos, dir, scene.frame.probeMin, scene.frame.probeMax, scene.frame.probePos);
    return scene.prefilteredMap.SampleLevel(scene.clampSampler, envDir, saturate(roughness) * 5.0f).rgb * scene.frame.ambientExposure;
}

// Checks if an opaque ray hit projects cleanly onto the screen-space opaque
// radiance cache (`texTransLighting`), giving full clustered lighting, soft
// shadows, RCGI bounce, and emissive accuracy when visible on screen.
bool TrySampleScreenCache(float3 hitWorldPos, float hitT, float roughness, out float3 outRadiance) {
    outRadiance = float3(0.0f);
    float4 clip = mul(scene.frame.unjitteredViewProj, float4(hitWorldPos, 1.0f));
    if (clip.w <= 0.1f) {
        return false;
    }
    float2 uv = clip.xy / clip.w * 0.5f + 0.5f;
    if (any(uv < 0.002f) || any(uv > 0.998f)) {
        return false;
    }
    float sceneDepth = texDepth.SampleLevel(pointSampler, uv, 0.0f);
    if (sceneDepth >= 1.0f) {
        return false;
    }
    float3 sceneWorld = ReconstructWorldPos(uv, sceneDepth, scene.frame.invViewProj);
    float  err        = length(sceneWorld - hitWorldPos);
    float  tol        = max(0.08f, hitT * 0.03f);
    if (err > tol) {
        return false;
    }
    float maxLod     = log2(max(float(pc.width), float(pc.height)));
    float projScaleY = 1.0f / max(abs(scene.frame.invProj[1][1]), 1.0e-4f);
    float lod        = clamp(ComputeReflectionConeLod(roughness, hitT, clip.w, float2(pc.width, pc.height), projScaleY, uint(maxLod) + 1u), 0.0f, min(maxLod, 6.0f));
    outRadiance  = texTransLighting.SampleLevel(scene.clampSampler, uv, lod).rgb;
    return IsFiniteFloat3(outRadiance);
}

// Full textured PBR evaluation for an off-screen ray hit (or secondary bounce)
// with hardware RT sun shadow ray and ShadowAtlas PCF punctual lights.
// `rayRoughness` is the incoming specular/transmission cone roughness (NOT the
// hit wall's roughness) so crystal-clear mirrors and windows keep sharp detail.
float3 ShadeForwardHitTextured(ForwardRayHitSurface surf, float3 incomingRayDir, float hitT, float rayRoughness, bool allowScreenCache, bool allowShadowRay) {
    if (surf.isUnlit) {
        return min(surf.baseColor.rgb + surf.emissive, float3(32768.0f));
    }

    if (allowScreenCache) {
        float3 cached;
        if (TrySampleScreenCache(surf.worldPos, hitT, rayRoughness, cached)) {
            return cached;
        }
    }

    float3 N     = surf.shadingNormal;
    float3 V     = SafeNormalize(-incomingRayDir, N);
    float  NdotV = saturate(dot(N, V));
    float3 F0    = lerp(float3(kDielectricF0), surf.baseColor.rgb, surf.metallic);
    float3 F_env = SpecularFresnelRoughness(NdotV, F0, 1.0f, surf.roughness);
    float3 kD    = (float3(1.0f) - F_env) * (1.0f - surf.metallic);
    float3 outC  = surf.emissive;

    // 1. Directional sun with RT shadow ray.
    float3 sunDir  = SafeNormalize(scene.frame.lightDir.xyz, float3(0.0f, 1.0f, 0.0f));
    float  nDotSun = max(dot(N, sunDir), 0.0f);
    if (nDotSun > 0.0f && any(scene.frame.sunRadiance.xyz > 0.0f)) {
        bool vis = true;
        if (allowShadowRay) {
            vis = TraceRcgiShadowVisibility(tlas, surf.worldPos + surf.geomNormal * 0.02f, sunDir, 250.0f);
        }
        if (vis) {
            float3 H   = SafeNormalize(V + sunDir, N);
            float3 F_s = SpecularFresnel(saturate(dot(H, V)), F0, 1.0f);
            float3 sp  = SpecularGGX(N, V, sunDir, H, surf.roughness, F_s, N, N, 0.0f);
            float3 kdS = (float3(1.0f) - F_s) * (1.0f - surf.metallic);
            outC += (kdS * surf.baseColor.rgb * (1.0f / kPi) + sp) * scene.frame.sunRadiance.xyz * nDotSun;
        }
    }

    // 2. Punctual lights with ShadowAtlas PCF (zero extra BVH rays!).
    if (scene.frame.lightCount > 0u) {
        uint atlasW = 0u, atlasH = 0u;
        shadowAtlas.GetDimensions(atlasW, atlasH);
        uint2 atlasDim  = uint2(atlasW, atlasH);
        uint  maxLights = min(scene.frame.lightCount, 24u);

        for (uint li = 0u; li < maxLights; ++li) {
            Light light = scene.lights[li];
            if (light.type == LightType::Directional || light.type == LightType::Sun || light.type == LightType::Area || light.intensity <= 0.0f) {
                continue;
            }
            float3 toL    = light.position - surf.worldPos;
            float  distSq = dot(toL, toL);
            float  range  = max(light.range, 0.05f);
            if (distSq >= range * range) {
                continue;
            }
            float  dist  = sqrt(max(distSq, 1.0e-4f));
            float3 L     = toL / dist;
            float  nDotL = max(dot(N, L), 0.0f);
            if (nDotL <= 0.0f) {
                continue;
            }
            float ratio = dist / range;
            float win   = saturate(1.0f - ratio * ratio);
            win *= win;
            float atten = win / (distSq + 1.0f);
            if (light.type == LightType::Spot && light.outerConeCos > -0.5f) {
                float cosA = dot(-L, SafeNormalize(light.direction, float3(0.0f, -1.0f, 0.0f)));
                atten *= pow(saturate((cosA - light.outerConeCos) / max(light.innerConeCos - light.outerConeCos, 1.0e-4f)), 2.0f);
            }
            if (atten <= 1.0e-5f) {
                continue;
            }

            float vis = SampleShadowAtlasPCF(light, surf.worldPos, surf.geomNormal, nDotL, shadowAtlas, shadowSampler, shadowTiles, atlasDim);
            if (vis > 0.0f) {
                float3 H   = SafeNormalize(V + L, N);
                float3 F_p = SpecularFresnel(saturate(dot(H, V)), F0, 1.0f);
                float3 sp  = SpecularGGX(N, V, L, H, surf.roughness, F_p, N, N, 0.0f);
                float3 kdP = (float3(1.0f) - F_p) * (1.0f - surf.metallic);
                outC += (kdP * surf.baseColor.rgb * (1.0f / kPi) + sp) * light.color * (light.intensity * atten * nDotL * vis);
            }
        }
    }

    // 3. Diffuse indirect floor (ambient cube or SH) + box-parallax specular IBL.
    float3 irradiance = surf.hasAmbientCube
                            ? SampleAmbientCube(scene.g_instances[surf.instanceIndex], N)
                            : EvaluateSH(N, scene.frame.sh) * scene.frame.ambientExposure;
    outC += surf.baseColor.rgb * kD * irradiance;

    float2 envBRDF = scene.brdfLUT.SampleLevel(scene.clampSampler, float2(NdotV, surf.roughness), 0.0f).rg;
    float3 FssEss  = F0 * envBRDF.x + envBRDF.y;
    outC += SampleEnvOrSkybox(surf.worldPos, reflect(-V, N), surf.roughness, false) * FssEss;

    return IsFiniteFloat3(outC) ? clamp(outC, float3(0.0f), float3(32768.0f)) : float3(0.0f);
}

// Inline RayQuery returning the closest non-discarded hit across opaque world + transparent layers.
bool TraceForwardSceneRay(
    float3 origin,
    float3 dir,
    float  tMin,
    float  tMax,
    uint   rayMask,
    out ForwardRayHitSurface outHit,
    out float outHitT
) {
    outHit  = (ForwardRayHitSurface) 0;
    outHitT = tMax;
    float curTMin = tMin;

    // Step past alpha-masked cutout holes even if the BLAS wasn't flagged non-opaque.
    for (uint attempt = 0u; attempt < 6u; ++attempt) {
        RayDesc ray;
        ray.Origin    = origin;
        ray.Direction = dir;
        ray.TMin      = curTMin;
        ray.TMax      = tMax;

        RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
        q.TraceRayInline(tlas, RAY_FLAG_NONE, rayMask, ray);
        while (q.Proceed()) {
            if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE) {
                ForwardRayHitSurface cand = FetchForwardHitSurface(
                    q.CandidateInstanceID(), q.CandidatePrimitiveIndex(), q.CandidateTriangleBarycentrics(),
                    ray.Origin, ray.Direction, q.CandidateTriangleRayT()
                );
                if (cand.alphaMode == 1u && cand.baseColor.a < cand.alphaCutoff) {
                    continue;
                }
                q.CommitNonOpaqueTriangleHit();
            }
        }
        if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT) {
            return false;
        }

        float t = q.CommittedRayT();
        ForwardRayHitSurface hit = FetchForwardHitSurface(
            q.CommittedInstanceID(), q.CommittedPrimitiveIndex(), q.CommittedTriangleBarycentrics(),
            ray.Origin, ray.Direction, t
        );
        if (hit.alphaMode == 1u && hit.baseColor.a < hit.alphaCutoff) {
            curTMin = t + 0.002f;
            if (curTMin >= tMax) {
                return false;
            }
            continue;
        }

        outHit  = hit;
        outHitT = t;
        return true;
    }
    return false;
}

float3 TraceForwardReflectionRay(
    float3 worldPos,
    float3 N,
    float3 R,
    float2 screenUV,
    float  viewDepth,
    float  roughness
) {
    float3 envFallback = SampleEnvOrSkybox(worldPos, R, roughness, false);
    if ((pc.flags & 1u) != 0u && roughness >= 0.30f) {
        envFallback = SampleRcgiRoughSpecular(
            screenUV, float2(pc.width, pc.height), worldPos, N, R, roughness, viewDepth, envFallback,
            pc.giIntensity, texRcgiProbes, texRcgiCascade0
        );
    }

    if (roughness > pc.roughnessCutoff) {
        return envFallback;
    }

    ForwardRayHitSurface hit;
    float hitT = 0.0f;
    float3 origin = worldPos + N * 0.01f;
    float3 reflRadiance = envFallback;

    if (TraceForwardSceneRay(origin, R, 0.005f, 250.0f, kRayMaskWorld | kRayMaskTransparent, hit, hitT)) {
        if (!hit.isTransparentClass || hit.transmission <= 1.0e-4f) {
            reflRadiance = ShadeForwardHitTextured(hit, R, hitT, roughness, true, true);
        } else {
            // Single transparent hit in reflection: blend its specular reflection over its tinted background.
            float3 hV   = SafeNormalize(-R, hit.shadingNormal);
            float  hNV  = saturate(dot(hit.shadingNormal, hV));
            float  eta  = (hit.ior - 1.0f) / (hit.ior + 1.0f);
            float3 hF0  = lerp(float3(eta * eta), hit.baseColor.rgb, hit.metallic);
            float3 hF   = SpecularFresnelRoughness(hNV, hF0, 1.0f, hit.roughness);
            float3 hRef = SampleEnvOrSkybox(hit.worldPos, reflect(R, hit.shadingNormal), hit.roughness, false);
            float3 behind = envFallback;
            ForwardRayHitSurface bHit;
            float bT = 0.0f;
            if (TraceForwardSceneRay(hit.worldPos + R * 0.004f, R, 0.002f, 250.0f, kRayMaskWorld, bHit, bT)) {
                behind = ShadeForwardHitTextured(bHit, R, bT, max(roughness, hit.roughness), true, false);
            }
            float3 tW = (float3(1.0f) - hF) * (1.0f - hit.metallic) * hit.transmission * hit.baseColor.rgb;
            reflRadiance = hit.emissive + hRef * hF + behind * tW;
        }
    } else {
        reflRadiance = SampleEnvOrSkybox(worldPos, R, roughness, true);
    }

    float tier2Blend = smoothstep(0.20f, max(pc.roughnessCutoff, 0.21f), roughness);
    return lerp(reflRadiance, envFallback, tier2Blend);
}

// Multi-bounce refraction / transmission traversal through opaque world + glass stacks.
float3 TraceForwardTransmissionChain(
    float3 startWorldPos,
    float3 startDir,
    float3 startThroughput,
    float3 startTint,
    float  startThickness,
    bool   startInsideVolume,
    float  coneRoughness,
    uint   maxBounces
) {
    float3 accum      = float3(0.0f);
    float3 throughput = startThroughput;
    float3 origin     = startWorldPos;
    float3 dir        = startDir;
    float3 curTint    = startTint;
    float  curThick   = startThickness;
    bool   insideVol  = startInsideVolume;
    float  curConeR   = coneRoughness;

    for (uint bounce = 0u; bounce < maxBounces; ++bounce) {
        if (max(throughput.r, max(throughput.g, throughput.b)) < 0.004f) {
            break;
        }

        ForwardRayHitSurface hit;
        float hitT = 0.0f;
        if (!TraceForwardSceneRay(origin, dir, 0.003f, 250.0f, kRayMaskWorld | kRayMaskTransparent, hit, hitT)) {
            accum += throughput * SampleEnvOrSkybox(origin, dir, 0.0f, true);
            break;
        }

        bool isOpaqueStop = !hit.isTransparentClass || (hit.alphaMode != 2u && hit.transmission <= 1.0e-4f);

        // Beer-Lambert volume attenuation while traversing inside a thick dielectric solid.
        // If an open single-sided mesh with volume thickness hits an opaque wall without
        // an exit face, clamp the optical path to one nominal thickness so panes never
        // collapse to black across room-scale distances.
        if (insideVol && curThick > 1.0e-5f) {
            float3 safeTint  = clamp(curTint, float3(0.001f), float3(1.0f));
            float  pathRatio = isOpaqueStop ? 1.0f : clamp(hitT / max(curThick, 0.01f), 0.0f, 4.0f);
            throughput *= pow(safeTint, pathRatio);
        }

        if (isOpaqueStop) {
            accum += throughput * ShadeForwardHitTextured(hit, dir, hitT, curConeR, true, true);
            break;
        }

        // Transparent or alpha-blended intermediate hit.
        float3 N   = hit.shadingNormal;
        float3 V   = SafeNormalize(-dir, N);
        float  NdotV = saturate(dot(N, V));

        if (hit.alphaMode == 2u && hit.transmission <= 1.0e-4f) {
            float3 shaded = ShadeForwardHitTextured(hit, dir, hitT, curConeR, false, false);
            accum += throughput * shaded * hit.baseColor.a;
            throughput *= (1.0f - hit.baseColor.a);
            origin = hit.worldPos + dir * 0.004f;
            continue;
        }

        curConeR = max(curConeR, hit.roughness);

        // Intermediate transmissive glass wall / bottle surface.
        float  eta  = (hit.ior - 1.0f) / (hit.ior + 1.0f);
        float3 hF0  = lerp(float3(eta * eta), hit.baseColor.rgb, hit.metallic);
        float3 hF   = (hit.ior > 1.0f || hit.metallic > 0.0f) ? SpecularFresnelRoughness(NdotV, hF0, 1.0f, hit.roughness) : float3(0.0f);
        float3 hRef = SampleEnvOrSkybox(hit.worldPos, reflect(dir, N), hit.roughness, false);
        float3 hDif = hit.baseColor.rgb * (1.0f - hit.metallic) * (1.0f - hit.transmission) *
                      (EvaluateSH(N, scene.frame.sh) * scene.frame.ambientExposure);

        // Quick direct sun specular highlight on interior glass layers.
        float3 sunDir  = SafeNormalize(scene.frame.lightDir.xyz, N);
        float  nDotSun = max(dot(N, sunDir), 0.0f);
        float3 hSpec   = float3(0.0f);
        if (nDotSun > 0.0f && any(scene.frame.sunRadiance.xyz > 0.0f)) {
            float3 H = SafeNormalize(V + sunDir, N);
            hSpec += SpecularGGX(N, V, sunDir, H, hit.roughness, SpecularFresnel(saturate(dot(H, V)), hF0, 1.0f), N, N, 0.0f) *
                     scene.frame.sunRadiance.xyz * nDotSun;
        }

        accum += throughput * (hit.emissive + hDif * (float3(1.0f) - hF) + hRef * hF + hSpec);
        float3 hitTransFilter = (float3(1.0f) - hF) * (1.0f - hit.metallic) * hit.transmission * hit.baseColor.rgb;
        throughput *= hitTransFilter;

        // Solid dielectric volume -> full Snell refraction + Total Internal Reflection.
        // Thin-walled double-sided shell (thickness == 0, e.g. wine glass bowls) ->
        // keep ray direction continuous across parallel walls.
        if (hit.volumeThicknessM > 1.0e-5f) {
            float etaRatio = hit.isFrontFace ? (1.0f / hit.ior) : hit.ior;
            float3 refr    = refract(dir, N, etaRatio);
            if (dot(refr, refr) < 1.0e-6f) {
                // Total Internal Reflection!
                dir    = reflect(dir, N);
                origin = hit.worldPos + N * 0.004f;
                // Staying inside the dielectric volume.
            } else {
                dir       = normalize(refr);
                origin    = hit.worldPos + dir * 0.004f;
                insideVol = hit.isFrontFace;
                if (insideVol) {
                    curTint  = hit.baseColor.rgb;
                    curThick = hit.volumeThicknessM;
                }
            }
        } else {
            origin = hit.worldPos + dir * 0.004f;
        }
    }

    return accum;
}

#endif // !DISABLE_RTR

// Exact back-to-front raster resolve over up to kMaxResolvedLayers nearest fragments.
float3 ResolveRasterStack(uint2 px, float2 screenUV, float opaqueDepth, TransparentNode layers[kMaxResolvedLayers], uint count) {
    float3 baseHdr = outHdrColor[px].rgb;
    float  maxLod  = log2(max(float(pc.width), float(pc.height)));

    // Compute cumulative refraction offset & frosted blur across transmissive layers.
    float2 totalOffset     = float2(0.0f);
    float  maxTransRough   = 0.0f;
    float  closestGlassZ   = opaqueDepth;
    bool   anyTransmissive = false;

    for (uint i = 0u; i < count; ++i) {
        UnpackedTransparentNode u = UnpackTransparentNode(layers[i]);
        if ((u.flags & kTransNodeFlagTransmissive) != 0u) {
            anyTransmissive = true;
            totalOffset += u.refractOffset;
            maxTransRough = max(maxTransRough, u.transRoughness);
            closestGlassZ = min(closestGlassZ, u.depth);
        }
    }

    float3 accum = baseHdr;
    if (anyTransmissive) {
        totalOffset = clamp(totalOffset, float2(-0.10f, -0.10f), float2(0.10f, 0.10f));
        float offsetMag = length(totalOffset);
        if (offsetMag > 1.0e-4f || maxTransRough > 0.01f) {
            float2 refractUV = ValidateRefractionUV(screenUV, totalOffset, closestGlassZ, texDepth, pointSampler);
            float  lod       = clamp(maxTransRough * maxLod, 0.0f, maxLod);
            float3 refrHdr   = texTransLighting.SampleLevel(scene.clampSampler, refractUV, lod).rgb;
            float  blendToRefr = saturate(max(offsetMag * 400.0f, maxTransRough * 8.0f));
            accum = lerp(baseHdr, refrHdr, blendToRefr);
        }
    }

    // Back-to-front compositing: furthest layer first, frontmost glass last.
    for (int i = int(count) - 1; i >= 0; --i) {
        UnpackedTransparentNode u = UnpackTransparentNode(layers[uint(i)]);
        if ((u.flags & kTransNodeFlagAdditive) != 0u) {
            accum += u.layerRgb;
        } else {
            accum = u.layerRgb + u.layerTrans * accum;
        }
    }

    return IsFiniteFloat3(accum) ? clamp(accum, float3(0.0f), float3(32768.0f)) : baseHdr;
}

[shader("compute")]
[numthreads(8, 8, 1)]
void CSMain(uint3 dtid: SV_DispatchThreadID) {
    uint2 px = dtid.xy;
    if (px.x >= pc.width || px.y >= pc.height) {
        return;
    }

    uint64_t headAddr = scene.frame.transHeadAddress;
    uint64_t nodeAddr = scene.frame.transNodeAddress;
    if (headAddr == 0 || nodeAddr == 0 || pc.maxNodes == 0u) {
        return;
    }

    uint headIdx = ((uint*) headAddr)[px.y * pc.width + px.x];
    if (headIdx == kInvalidTransNode || headIdx >= pc.maxNodes) {
        return;
    }

    float opaqueDepth = texDepth.Load(int3(px, 0));
    TransparentNode layers[kMaxResolvedLayers];
    uint count = GatherSortedTransparentLayers(headIdx, nodeAddr, pc.maxNodes, opaqueDepth, layers);
    if (count == 0u) {
        return;
    }

    float2 screenUV = (float2(px) + 0.5f) / max(float2(pc.width, pc.height), float2(1.0f));

#ifndef DISABLE_RTR
    if (pc.enableRT != 0u && scene.frame.fullBright == 0) {
        // Composite front non-transmissive alpha-blend/additive layers over the first
        // transmissive (or opaque) layer traced through the TLAS.
        float3 frontRgb   = float3(0.0f);
        float3 frontTrans = float3(1.0f);
        int    glassIdx   = -1;

        for (uint i = 0u; i < count; ++i) {
            UnpackedTransparentNode u = UnpackTransparentNode(layers[i]);
            if ((u.flags & kTransNodeFlagTransmissive) != 0u) {
                glassIdx = int(i);
                break;
            }
            if ((u.flags & kTransNodeFlagOpaqueTrans) != 0u || (u.flags & kTransNodeFlagUnlit) != 0u ||
                ((u.flags & kTransNodeFlagAlphaBlend) == 0u && (u.flags & kTransNodeFlagAdditive) == 0u)) {
                // Opaque transmission-mask texel (R=0) or opaque unlit stops traversal cleanly.
                float3 finalCol = frontRgb + frontTrans * u.layerRgb;
                outHdrColor[px] = float4(clamp(finalCol, float3(0.0f), float3(32768.0f)), outHdrColor[px].a);
                return;
            }
            if ((u.flags & kTransNodeFlagAdditive) != 0u) {
                frontRgb += frontTrans * u.layerRgb;
            } else {
                frontRgb += frontTrans * u.layerRgb;
                frontTrans *= u.layerTrans;
            }
        }

        if (glassIdx < 0) {
            float3 finalCol = frontRgb + frontTrans * outHdrColor[px].rgb;
            outHdrColor[px] = float4(clamp(finalCol, float3(0.0f), float3(32768.0f)), outHdrColor[px].a);
            return;
        }

        UnpackedTransparentNode g = UnpackTransparentNode(layers[uint(glassIdx)]);
        float3 worldPos  = ReconstructWorldPos(screenUV, g.depth, scene.frame.invViewProj);
        float  viewDepth = max(mul(scene.frame.unjitteredViewProj, float4(worldPos, 1.0f)).w, scene.frame.nearZ);
        float3 N         = g.normal;
        float3 V         = SafeNormalize(scene.frame.camPos.xyz - worldPos, N);
        float  NdotV     = saturate(dot(N, V));

        float3 dielecF0 = float3(pow((g.ior - 1.0f) / (g.ior + 1.0f), 2.0f));
        float3 F0       = lerp(dielecF0, g.tint, g.metallic);
        float3 F        = (g.ior > 1.0f || g.metallic > 0.0f) ? SpecularFresnelRoughness(NdotV, F0, 1.0f, g.roughness) : float3(0.0f);
        float3 R        = reflect(-V, N);

        float3 reflRad = TraceForwardReflectionRay(worldPos, N, R, screenUV, viewDepth, g.roughness);

        bool   isThinWalled = (g.flags & kTransNodeFlagThinWalled) != 0u || g.volumeThicknessM <= 1.0e-5f;
        bool   isFrontFace  = (g.flags & kTransNodeFlagFrontFace) != 0u;
        float3 refrDir      = -V;
        bool   enteringVol  = false;
        if (!isThinWalled) {
            float  etaRatio = isFrontFace ? (1.0f / g.ior) : g.ior;
            float3 bent     = refract(-V, N, etaRatio);
            if (dot(bent, bent) < 1.0e-6f) {
                // Total Internal Reflection on entry/exit face.
                refrDir = reflect(-V, N);
            } else {
                refrDir     = normalize(bent);
                enteringVol = isFrontFace;
            }
        }

        float eps = max(0.004f, viewDepth * 0.0005f);
        float3 startOrigin     = worldPos + refrDir * eps;
        float3 startThroughput = (float3(1.0f) - F) * (1.0f - g.metallic) * g.transmission * g.tint;
        uint   bounces         = clamp(pc.maxBounces, 2u, 6u);
        float3 transRad        = TraceForwardTransmissionChain(
            startOrigin, refrDir, startThroughput, g.tint, g.volumeThicknessM, enteringVol, g.roughness, bounces
        );

        // Preserve direct sun + punctual specular + non-transmitted diffuse + emission captured at primary surface,
        // replacing the cubemap split-sum specular IBL with the exact ray-traced reflection (keeping direct highlights).
        float2 envBRDF       = scene.brdfLUT.SampleLevel(scene.clampSampler, float2(NdotV, g.roughness), 0.0f).rg;
        float3 FssEss        = F0 * envBRDF.x + envBRDF.y;
        float3 iblEst        = SampleEnvOrSkybox(worldPos, R, g.roughness, false) * FssEss;
        float3 capturedNoIbl = max(g.layerRgb - iblEst * g.coverage, float3(0.0f));
        float3 glassRgb      = (capturedNoIbl / max(g.coverage, 1.0e-4f)) + reflRad * FssEss + transRad;
        // Blend cleanly by alpha coverage if the glass also uses alphaMode == BLEND.
        float3 underGlass = ((g.flags & kTransNodeFlagAlphaBlend) != 0u && g.coverage < 0.999f)
                                ? TraceForwardTransmissionChain(worldPos + (-V) * eps, -V, float3(1.0f), float3(1.0f), 0.0f, false, 0.0f, bounces)
                                : float3(0.0f);
        float3 resolvedGlass = lerp(underGlass, glassRgb, g.coverage);
        float3 finalCol      = frontRgb + frontTrans * resolvedGlass;
        outHdrColor[px]      = float4(IsFiniteFloat3(finalCol) ? clamp(finalCol, float3(0.0f), float3(32768.0f)) : outHdrColor[px].rgb, outHdrColor[px].a);
        return;
    }
#endif

    float3 resolved = ResolveRasterStack(px, screenUV, opaqueDepth, layers, count);
    outHdrColor[px] = float4(resolved, outHdrColor[px].a);
}
