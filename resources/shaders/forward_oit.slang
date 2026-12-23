// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

module forward_oit;

import cluster_grid;
import pbr_helpers;
import uniforms;

// Mirror of cluster_math.slang's ClusterVolume and depth-slice helpers WITHOUT
// importing cluster_math.slang itself: cluster_math declares [[vk::constant_id]]
// globals (Cluster.Near / Cluster.Far), which causes Slang to reserve Descriptor
// Set 0 and shift ParameterBlock<GlobalSceneRegistry> `scene` from Set 0 to
// Set 1 in every shader that transitively imports forward_oit (e.g. basic.slang).
struct OitClusterVolume {
    uint offset;
    uint count;
};

[ForceInline]
uint OitViewDepthToClusterZWith(float viewDepth, float nearZ, float farZ) {
    if (viewDepth <= 0.0f || !isfinite(viewDepth)) {
        return 0u;
    }
    float n     = max(nearZ, 0.001f);
    float f     = max(farZ, n + 0.001f);
    float scale = float(Cluster.Depth) / log(f / n);
    float bias  = -(float(Cluster.Depth) * log(n)) / log(f / n);
    return uint(max(0.0f, log(viewDepth) * scale + bias));
}

[ForceInline]
uint OitClusterIndex(uint x, uint y, uint z) {
    uint cx = min(x, Cluster.Width - 1u);
    uint cy = min(y, Cluster.Height - 1u);
    uint cz = min(z, Cluster.Depth - 1u);
    return cx + (cy * Cluster.Width) + (cz * Cluster.Width * Cluster.Height);
}

public static const uint kInvalidTransNode = 0xFFFFFFFFu;
public static const uint kMaxResolvedLayers = 16u;
public static const uint kMaxLinkedListWalk = 64u;

public static const uint kTransFlagABufferActive = 1u << 0;
public static const uint kTransFlagRTActive      = 1u << 1;

public static const uint kTransNodeFlagFrontFace    = 1u << 20;
public static const uint kTransNodeFlagTransmissive = 1u << 21;
public static const uint kTransNodeFlagAlphaBlend   = 1u << 22;
public static const uint kTransNodeFlagAdditive     = 1u << 23;
public static const uint kTransNodeFlagUnlit        = 1u << 24;
public static const uint kTransNodeFlagOpaqueTrans  = 1u << 25;
public static const uint kTransNodeFlagThinWalled   = 1u << 26;
public static const uint kTransNodeInstanceMask     = 0xFFFFFu;

// Compact 48-byte (12 x uint32_t) per-fragment record for the forward A-buffer.
// Carries both the pre-shaded raster compositing terms (layerRgb + RGB
// transmittance + Snell screen-space refract offset) and the surface parameters
// required to launch exact multi-bounce RT refraction/reflection from the
// frontmost surviving layers during ForwardResolve.
public struct TransparentNode {
    public uint next;         // 0: linked-list pointer (kInvalidTransNode = tail)
    public float depth;       // 4: hardware NDC depth [0, 1]
    public uint layerRG;      // 8: half2(layerRgb.r, layerRgb.g)
    public uint layerBCov;    // 12: half2(layerRgb.b, coverage)
    public uint transRG;      // 16: half2(layerTrans.r, layerTrans.g)
    public uint transBRough;  // 20: half2(layerTrans.b, transRoughness)
    public uint refractUV;    // 24: half2(refractOffset.x, refractOffset.y)
    public uint normalOct;    // 28: snorm16x2 octahedral shading normal
    public uint tintRG;       // 32: half2(baseColor.r, baseColor.g)
    public uint tintBThick;   // 36: half2(baseColor.b, volumeThicknessM)
    public uint pbrPacked;    // 40: unorm8x4(transmission, (ior-1)/3, roughness, metallic)
    public uint meta;         // 44: instanceId[19:0] | kTransNodeFlag*
};

[ForceInline]
public uint OitPackHalf2(float a, float b) {
    float ca = isfinite(a) ? clamp(a, -65504.0f, 65504.0f) : 0.0f;
    float cb = isfinite(b) ? clamp(b, -65504.0f, 65504.0f) : 0.0f;
    return (f32tof16(ca) & 0xFFFFu) | ((f32tof16(cb) & 0xFFFFu) << 16);
}

[ForceInline]
public float2 OitUnpackHalf2(uint packed) {
    return float2(f16tof32(packed & 0xFFFFu), f16tof32(packed >> 16));
}

[ForceInline]
public uint PackSnorm16x2(float2 v) {
    int ix = int(round(clamp(v.x, -1.0f, 1.0f) * 32767.0f));
    int iy = int(round(clamp(v.y, -1.0f, 1.0f) * 32767.0f));
    return (uint(ix) & 0xFFFFu) | ((uint(iy) & 0xFFFFu) << 16);
}

[ForceInline]
public float2 UnpackSnorm16x2(uint packed) {
    int ix = int(packed << 16) >> 16;
    int iy = int(packed) >> 16;
    return clamp(float2(float(ix), float(iy)) / 32767.0f, float2(-1.0f), float2(1.0f));
}

[ForceInline]
public uint PackUnorm8x4(float a, float b, float c, float d) {
    uint ua = uint(round(saturate(a) * 255.0f));
    uint ub = uint(round(saturate(b) * 255.0f));
    uint uc = uint(round(saturate(c) * 255.0f));
    uint ud = uint(round(saturate(d) * 255.0f));
    return ua | (ub << 8) | (uc << 16) | (ud << 24);
}

[ForceInline]
public float4 UnpackUnorm8x4(uint packed) {
    return float4(
        float(packed & 0xFFu),
        float((packed >> 8) & 0xFFu),
        float((packed >> 16) & 0xFFu),
        float((packed >> 24) & 0xFFu)
    ) * (1.0f / 255.0f);
}

[ForceInline]
public TransparentNode PackTransparentNode(
    float depth,
    float3 layerRgb,
    float coverage,
    float3 layerTrans,
    float transRoughness,
    float2 refractOffset,
    float3 shadingNormal,
    float3 tint,
    float volumeThicknessM,
    float transmission,
    float ior,
    float roughness,
    float metallic,
    uint instanceId,
    uint flags
) {
    TransparentNode node;
    node.next        = kInvalidTransNode;
    node.depth       = depth;
    node.layerRG     = OitPackHalf2(max(layerRgb.r, 0.0f), max(layerRgb.g, 0.0f));
    node.layerBCov   = OitPackHalf2(max(layerRgb.b, 0.0f), saturate(coverage));
    node.transRG     = OitPackHalf2(saturate(layerTrans.r), saturate(layerTrans.g));
    node.transBRough = OitPackHalf2(saturate(layerTrans.b), saturate(transRoughness));
    node.refractUV   = OitPackHalf2(refractOffset.x, refractOffset.y);
    node.normalOct   = PackSnorm16x2(PackNormalOctahedron(SafeNormalize(shadingNormal, float3(0.0f, 1.0f, 0.0f))));
    node.tintRG      = OitPackHalf2(max(tint.r, 0.0f), max(tint.g, 0.0f));
    node.tintBThick  = OitPackHalf2(max(tint.b, 0.0f), max(volumeThicknessM, 0.0f));
    node.pbrPacked   = PackUnorm8x4(transmission, saturate((max(ior, 1.0f) - 1.0f) * (1.0f / 3.0f)), roughness, metallic);
    node.meta        = (instanceId & kTransNodeInstanceMask) | (flags & ~kTransNodeInstanceMask);
    return node;
}

public struct UnpackedTransparentNode {
    public float depth;
    public float3 layerRgb;
    public float coverage;
    public float3 layerTrans;
    public float transRoughness;
    public float2 refractOffset;
    public float3 normal;
    public float3 tint;
    public float volumeThicknessM;
    public float transmission;
    public float ior;
    public float roughness;
    public float metallic;
    public uint instanceId;
    public uint flags;
};

[ForceInline]
public UnpackedTransparentNode UnpackTransparentNode(TransparentNode node) {
    UnpackedTransparentNode u;
    float2 lrg = OitUnpackHalf2(node.layerRG);
    float2 lbc = OitUnpackHalf2(node.layerBCov);
    float2 trg = OitUnpackHalf2(node.transRG);
    float2 tbr = OitUnpackHalf2(node.transBRough);
    float2 tintrg = OitUnpackHalf2(node.tintRG);
    float2 tintbt = OitUnpackHalf2(node.tintBThick);
    float4 pbr = UnpackUnorm8x4(node.pbrPacked);

    u.depth            = node.depth;
    u.layerRgb         = float3(lrg.x, lrg.y, lbc.x);
    u.coverage         = lbc.y;
    u.layerTrans       = float3(trg.x, trg.y, tbr.x);
    u.transRoughness   = tbr.y;
    u.refractOffset    = OitUnpackHalf2(node.refractUV);
    u.normal           = UnpackNormalOctahedron(UnpackSnorm16x2(node.normalOct));
    u.tint             = float3(tintrg.x, tintrg.y, tintbt.x);
    u.volumeThicknessM = tintbt.y;
    u.transmission     = pbr.x;
    u.ior              = 1.0f + pbr.y * 3.0f;
    u.roughness        = max(pbr.z, 0.001f);
    u.metallic         = pbr.w;
    u.instanceId       = node.meta & kTransNodeInstanceMask;
    u.flags            = node.meta & ~kTransNodeInstanceMask;
    return u;
}

// Atomically allocates a slot in the A-buffer pool and prepends `node` to the
// pixel's linked list. Must only be invoked after fragment depth test passes.
[ForceInline]
public void PushTransparentNode(
    uint64_t headAddr,
    uint64_t nodeAddr,
    uint64_t counterAddr,
    uint maxNodes,
    uint screenW,
    uint screenH,
    uint2 px,
    TransparentNode node
) {
    if (headAddr == 0 || nodeAddr == 0 || counterAddr == 0 || maxNodes == 0u) {
        return;
    }
    if (px.x >= screenW || px.y >= screenH) {
        return;
    }

    uint nodeIdx = 0u;
    InterlockedAdd(((uint*) counterAddr)[0], 1u, nodeIdx);
    if (nodeIdx >= maxNodes) {
        return;
    }

    uint prevHead = kInvalidTransNode;
    uint pixelIdx = px.y * screenW + px.x;
    InterlockedExchange(((uint*) headAddr)[pixelIdx], nodeIdx, prevHead);
    node.next = prevHead;
    ((TransparentNode*) nodeAddr)[nodeIdx] = node;
}

// Walks the linked list for one pixel and keeps up to kMaxResolvedLayers
// NEAREST fragments sorted front-to-back (layers[0] is closest to the camera).
// If overdraw exceeds kMaxResolvedLayers, the furthest fragments are evicted so
// front glass surfaces never pop out.
public uint GatherSortedTransparentLayers(
    uint headIdx,
    uint64_t nodeAddr,
    uint maxNodes,
    float opaqueDepth,
    out TransparentNode layers[kMaxResolvedLayers]
) {
    uint count = 0u;
    uint cur   = headIdx;
    uint steps = 0u;

    while (cur != kInvalidTransNode && cur < maxNodes && steps < kMaxLinkedListWalk) {
        TransparentNode n = ((TransparentNode*) nodeAddr)[cur];
        cur = n.next;
        ++steps;

        // Defense-in-depth against drivers or pipelines emitting late-Z side effects:
        // discard any node strictly behind the opaque depth buffer (LESS_OR_EQUAL).
        if (n.depth > opaqueDepth) {
            continue;
        }

        if (count < kMaxResolvedLayers) {
            uint pos = count;
            while (pos > 0u && n.depth < layers[pos - 1u].depth) {
                layers[pos] = layers[pos - 1u];
                --pos;
            }
            layers[pos] = n;
            ++count;
        } else if (n.depth < layers[kMaxResolvedLayers - 1u].depth) {
            uint pos = kMaxResolvedLayers - 1u;
            while (pos > 0u && n.depth < layers[pos - 1u].depth) {
                layers[pos] = layers[pos - 1u];
                --pos;
            }
            layers[pos] = n;
        }
    }
    return count;
}

// Box-parallax-corrected environment lookup matching reflection.slang so
// forward glass and clearcoat surfaces agree with deferred interior probes.
[ForceInline]
public float3 BoxParallaxEnvDir(float3 worldPos, float3 R, float4 probeMin, float4 probeMax, float4 probePos) {
    if (probeMin.w <= 0.0f) {
        return R;
    }
    float3 boxCenter      = (probeMax.xyz + probeMin.xyz) * 0.5f;
    float3 boxExtent      = (probeMax.xyz - probeMin.xyz) * 0.5f;
    float3 distFromCenter = abs(worldPos - boxCenter);
    float normDist = max(
        max(distFromCenter.x / max(boxExtent.x, 0.0001f), distFromCenter.y / max(boxExtent.y, 0.0001f)),
        distFromCenter.z / max(boxExtent.z, 0.0001f)
    );
    float boxFade = smoothstep(1.0f, 0.9f, normDist);
    if (boxFade <= 0.0f) {
        return R;
    }
    float3 boxR = BoxParallaxCorrection(worldPos, R, probeMin.xyz, probeMax.xyz, probePos.xyz);
    return SafeNormalize(lerp(R, boxR, boxFade), R);
}

// Depth-guarded screen-space refraction tap: rejects offsets that land on a
// foreground object closer than the glass layer (prevents table/plate halos).
[ForceInline]
public float2 ValidateRefractionUV(
    float2 screenUV,
    float2 refractOffset,
    float glassDepth,
    Texture2D<float> texDepth,
    SamplerState pointSampler
) {
    float2 candidate = saturate(screenUV + refractOffset);
    float tapDepth   = texDepth.SampleLevel(pointSampler, candidate, 0.0f);
    if (tapDepth < glassDepth - 1.0e-4f) {
        // Retry half-step before giving up so grazing silhouettes stay smooth.
        float2 halfCand = saturate(screenUV + refractOffset * 0.35f);
        float halfDepth = texDepth.SampleLevel(pointSampler, halfCand, 0.0f);
        return (halfDepth < glassDepth - 1.0e-4f) ? screenUV : halfCand;
    }
    return candidate;
}

// Evaluates clustered punctual Point/Spot lights via BDA cluster buffers so
// forward raster passes (both opaque clearcoat/sheen/aniso and captured glass)
// receive the same dynamic lamp highlights as the deferred path.
public float3 EvaluateForwardPunctualBDA(
    float2 screenUV,
    float viewDepth,
    float3 worldPos,
    float3 N,
    float3 V,
    float3 albedo,
    float roughness,
    float metallic,
    float3 F0,
    float f90,
    float3 T,
    float3 B,
    float anisoStrength,
    float3 coatN,
    float coatRough,
    float coatFactor,
    float3 sheenColor,
    float sheenRough,
    float diffuseScale,
    FrameUniforms frame,
    StructuredBuffer<Light> lights
) {
    if (frame.lightCount == 0u || frame.clusterGridAddress == 0 || frame.clusterIndexAddress == 0) {
        return float3(0.0f);
    }

    uint cIdx = OitClusterIndex(
        uint(saturate(screenUV.x) * float(Cluster.Width)),
        uint(saturate(screenUV.y) * float(Cluster.Height)),
        OitViewDepthToClusterZWith(viewDepth, frame.nearZ, frame.farZ)
    );
    OitClusterVolume cluster = ((OitClusterVolume*) frame.clusterGridAddress)[cIdx];
    uint count = min(cluster.count, 64u);

    float3 sum   = float3(0.0f);
    float NdotV  = saturate(dot(N, V));
    float cNdotV = saturate(dot(coatN, V));

    for (uint i = 0u; i < count; ++i) {
        uint l = ((uint*) frame.clusterIndexAddress)[cluster.offset + i];
        if (l >= frame.lightCount) {
            continue;
        }
        Light light = lights[l];
        if (light.type == LightType::Directional || light.type == LightType::Sun || light.type == LightType::Area || light.intensity <= 0.0f) {
            continue;
        }

        float3 L_unnorm = light.position - worldPos;
        float range     = max(light.range, 0.001f);
        float distSq    = dot(L_unnorm, L_unnorm);
        if (distSq >= range * range) {
            continue;
        }
        float dist   = sqrt(distSq);
        float3 L_p   = L_unnorm / (dist + 1.0e-5f);
        float NdotL  = max(dot(N, L_p), 0.0f);
        float cNdotL = max(dot(coatN, L_p), 0.0f);
        if (NdotL <= 0.0f && cNdotL <= 0.0f) {
            continue;
        }

        float distRatio = dist / range;
        float window    = saturate(1.0f - distRatio * distRatio);
        window *= window;
        float atten = window / (distSq + 1.0f);

        if (light.type == LightType::Spot && light.outerConeCos > -0.5f) {
            float3 spotDir  = SafeNormalize(light.direction, float3(0.0f, -1.0f, 0.0f));
            float cosAngle  = dot(-L_p, spotDir);
            float spotAtten = saturate((cosAngle - light.outerConeCos) / max(light.innerConeCos - light.outerConeCos, 1.0e-4f));
            atten *= spotAtten * spotAtten;
        }
        if (atten <= 1.0e-6f) {
            continue;
        }

        float3 radiance = light.color * (light.intensity * atten);
        float3 contrib  = float3(0.0f);
        float coatF     = 0.0f;

        if (NdotL > 0.0f) {
            float3 H    = SafeNormalize(V + L_p, N);
            float3 F_p  = SpecularFresnel(saturate(dot(H, V)), F0, f90);
            float3 spec = SpecularGGX(N, V, L_p, H, roughness, F_p, T, B, anisoStrength);
            float3 kD   = (float3(1.0f) - F_p) * (1.0f - metallic) * diffuseScale;
            contrib     = (kD * albedo * (1.0f / 3.14159265f) + spec) * NdotL;
            if (any(sheenColor > 0.0f)) {
                float sAtten = SheenAlbedoScaling(sheenColor, sheenRough, NdotV, NdotL);
                contrib = contrib * sAtten + sheenColor * SheenCharlieBRDF(N, V, L_p, H, sheenRough) * NdotL;
            }
        }

        if (coatFactor > 1.0f / 255.0f && cNdotL > 0.0f) {
            float3 Hc   = SafeNormalize(V + L_p, coatN);
            float VdotH = saturate(dot(Hc, V));
            coatF       = coatFactor * (0.04f + 0.96f * pow(1.0f - VdotH, 5.0f));
            float3 cSp  = SpecularGGX(coatN, V, L_p, Hc, max(coatRough, 0.04f), float3(coatF), coatN, coatN, 0.0f);
            contrib     = contrib * (1.0f - coatF) + cSp * cNdotL;
        } else if (coatFactor > 1.0f / 255.0f) {
            float fBase = coatFactor * (0.04f + 0.96f * pow(1.0f - cNdotV, 5.0f));
            contrib *= (1.0f - fBase);
        }

        sum += contrib * radiance;
    }

    return sum;
}
