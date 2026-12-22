module pbr_helpers;

__exported import hash;
__exported import blue_noise;
__exported import instance_data;
__exported import math.math;
__exported import math.transform;
import sampling;
__exported import uniforms;
__exported import vertex_format;

public static const float3 HemisphereSamples[8] = { float3(0.35517f, -0.06385f, 0.93261f), float3(-0.19134f, 0.37512f, 0.90695f),
                                                    float3(0.52841f, 0.50284f, 0.68412f),  float3(-0.67215f, -0.32111f, 0.66723f),
                                                    float3(0.11211f, -0.78121f, 0.61432f), float3(-0.73211f, 0.42152f, 0.53512f),
                                                    float3(0.81232f, -0.31211f, 0.49312f), float3(0.05211f, 0.88121f, 0.47012f) };

public float GetRotationAngle(float2 screenPos, float timeOffset) {
    float temporalOffset = timeOffset * 1.61803398875f * 10.0f;
    return InterleavedGradientNoise(screenPos + temporalOffset);
}

public float GetShadowDither(float2 screenPos) {
    return InterleavedGradientNoise(screenPos);
}

public float2 PackNormalOctahedron(float3 N) {
    N /= (abs(N.x) + abs(N.y) + abs(N.z));
    float2 s = float2(N.x >= 0.0 ? 1.0 : -1.0, N.y >= 0.0 ? 1.0 : -1.0);
    return N.z >= 0.0 ? N.xy : (1.0 - abs(N.yx)) * s;
}

public float3 UnpackNormalOctahedron(float2 oct) {
    float3 N = float3(oct, 1.0 - abs(oct.x) - abs(oct.y));
    float2 s = float2(N.x >= 0.0 ? 1.0 : -1.0, N.y >= 0.0 ? 1.0 : -1.0);
    if (N.z < 0.0) {
        N.xy = (1.0 - abs(N.yx)) * s;
    }
    return normalize(N);
}

public float3 ReconstructWorldPos(float2 uv, float depth, float4x4 invViewProj) {
    // One world, one depth range (the band is retired): plain NDC
    // reconstruction, where 1.0 still means no layer rasterized the pixel.
    float4 clipSpacePos  = float4(uv.x * 2.0f - 1.0f, uv.y * 2.0f - 1.0f, depth, 1.0f);
    float4 worldSpacePos = mul(invViewProj, clipSpacePos);
    float w = worldSpacePos.w;
    if (abs(w) < 1e-6f || w != w || abs(w) > 1e10f)
        return float3(0.0f, 0.0f, 0.0f);
    float3 pos = worldSpacePos.xyz / w;
    if (pos.x != pos.x || pos.y != pos.y || pos.z != pos.z)
        return float3(0.0f, 0.0f, 0.0f);
    if (abs(pos.x) > 1e10f || abs(pos.y) > 1e10f || abs(pos.z) > 1e10f)
        return float3(0.0f, 0.0f, 0.0f);
    return pos;
}

public bool IsFiniteFloat(float x) {
    return x == x && abs(x) < 1e20f;
}
public bool IsFiniteFloat3(float3 v) {
    return IsFiniteFloat(v.x) && IsFiniteFloat(v.y) && IsFiniteFloat(v.z);
}

public float SoftClamp(float x, float limit) {
    return limit * (1.0f - exp(-x / max(limit, 0.0001f)));
}

#define BLOCKER_SEARCH_SAMPLES 16
#define PCF_SAMPLES 16

public float FindBlocker(float2 uv, float zReceiver, float searchRadius, Texture2DArray<float> shadowMap, SamplerState linearSampler, uint cascadeIndex,
                         float shadowResolution, float2 dzDuv, float blockerBias, bool halved = false) {
    float blockerSum  = 0.0f;
    int   numBlockers = 0;

    const float safeRes   = max(shadowResolution, 1.0f);
    const float texelStep = 1.0f / safeRes;
    const float rInner    = min(searchRadius * 0.32f, 1.3f * texelStep);
    const float rMid      = min(searchRadius * 0.58f, max(3.0f * texelStep, searchRadius * 0.30f));

    // Unrotated concentric 1 + 4 + 4 + 7 layout (1 + 3 + 4 when halved).
    // Keeps the same 16/8 sample count without runtime trig or filterRadius
    // jitter, seals the center against 1-texel casters, and puts the outer ring
    // at searchRadius (incircle cos(pi/7) ~= 0.901 full, cos(pi/4) ~= 0.707
    // halved) so CalculateShadowPCSS can bound filterRadius strictly inside it.
    static const float2 kFullDirs[BLOCKER_SEARCH_SAMPLES] = {
        float2(0.000000f, 0.000000f),
        float2(0.707107f, 0.707107f),   float2(-0.707107f, 0.707107f),
        float2(-0.707107f, -0.707107f), float2(0.707107f, -0.707107f),
        float2(1.000000f, 0.000000f),   float2(0.000000f, 1.000000f),
        float2(-1.000000f, 0.000000f),  float2(0.000000f, -1.000000f),
        float2(0.975897f, 0.218230f),   float2(0.437843f, 0.899051f),
        float2(-0.429916f, 0.902869f),  float2(-0.973940f, 0.226808f),
        float2(-0.784567f, -0.620044f), float2(-0.004399f, -0.999990f),
        float2(0.779081f, -0.626923f),
    };
    static const float2 kHalvedDirs[BLOCKER_SEARCH_SAMPLES / 2] = {
        float2(0.000000f, 0.000000f),
        float2(0.939373f, 0.342898f),   float2(-0.766645f, 0.642072f),
        float2(-0.172728f, -0.984970f),
        float2(0.923880f, 0.382683f),   float2(-0.382683f, 0.923880f),
        float2(-0.923880f, -0.382683f), float2(0.382683f, -0.923880f),
    };

    const int sampleCount = halved ? (BLOCKER_SEARCH_SAMPLES / 2) : BLOCKER_SEARCH_SAMPLES;
    for (int i = 0; i < sampleCount; ++i) {
        float2 offset;
        if (halved) {
            float ringR = (i == 0) ? 0.0f : ((i < 4) ? rInner : searchRadius);
            offset      = kHalvedDirs[i] * ringR;
        } else {
            float ringR = (i == 0) ? 0.0f : ((i < 5) ? rInner : ((i < 9) ? rMid : searchRadius));
            offset      = kFullDirs[i] * ringR;
        }
        float2 tapUV          = uv + offset;
        float2 snappedTapUV   = (floor(tapUV * safeRes) + 0.5f) * texelStep;
        float  zPlaneAtTap    = zReceiver + clamp(dot(dzDuv, snappedTapUV - uv), -0.02f, 0.02f);
        float  shadowMapDepth = shadowMap.SampleLevel(linearSampler, float3(tapUV, cascadeIndex), 0);

        if (shadowMapDepth < (zPlaneAtTap - blockerBias)) {
            blockerSum += shadowMapDepth;
            numBlockers++;
        }
    }

    if (numBlockers == 0)
        return -1.0f;
    return blockerSum / (float) numBlockers;
}

public float CalculateShadowPCSS(float4 shadowPos, float3 N, float3 L, float2 screenPos, Texture2DArray<float> shadowMap, SamplerComparisonState shadowSampler,
                                 SamplerState linearSampler, float shadowResolution, uint cascadeIndex, float worldDepthPerNdc, float texelSizeWorld,
                                 float2 dzDuv, float sunSize, bool reduced = false) {
    float3 projCoords = shadowPos.xyz / shadowPos.w;

    if (projCoords.x < 0.0 || projCoords.x > 1.0 || projCoords.y < 0.0 || projCoords.y > 1.0 || projCoords.z < 0.0 || projCoords.z > 1.0) {
        return 1.0f;
    }

    float zReceiver = projCoords.z;
    float safeRes   = max(shadowResolution, 1.0f);
    float texelSize = 1.0f / safeRes;

    float texelDepthNdc = texelSizeWorld / max(worldDepthPerNdc, 1e-4f);
    float constBias     = max(1.5f * texelDepthNdc, 0.00015f);
    float blockerBias   = max(2.25f * texelDepthNdc, 0.00025f);

    // Scale blocker search in world space so dense cascades do not return 1.0
    // before PCF fades out the outer penumbra, keeping maxFilterTexels strictly
    // inside FindBlocker's outer-ring incircle.
    float sunRad          = max(sunSize, 0.004f);
    float searchTexels    = clamp((sunRad * 6.0f) / max(texelSizeWorld, 1e-4f), 4.0f, 14.0f);
    float searchRadius    = searchTexels * texelSize;
    float avgBlockerDepth = FindBlocker(
        projCoords.xy, zReceiver, searchRadius, shadowMap, linearSampler, cascadeIndex, safeRes, dzDuv, blockerBias, reduced);

    if (avgBlockerDepth == -1.0f)
        return 1.0f;

    float worldDepthDiff  = max(0.0f, (zReceiver - avgBlockerDepth) * worldDepthPerNdc);
    float penumbraWorld   = worldDepthDiff * sunRad;
    float penumbraTexels  = penumbraWorld / max(texelSizeWorld, 1e-4f);
    float maxFilterTexels = min(12.0f, searchTexels * (reduced ? 0.65f : 0.85f));
    float filterRadius    = clamp(penumbraTexels, 1.25f, maxFilterTexels) * texelSize;

    float shadow = 0.0f;
    float angle  = GetShadowDither(screenPos) * 2.0f * 3.14159265f;

    const int pcfStride = reduced ? 2 : 1;
    const int pcfCount  = reduced ? (PCF_SAMPLES / 2) : PCF_SAMPLES;

    for (int i = 0; i < PCF_SAMPLES; i += pcfStride) {
        float2 offset      = VogelDisk(uint(i), uint(PCF_SAMPLES), angle) * filterRadius;
        float2 tapUV       = projCoords.xy + offset;
        float2 snappedTap  = (floor(tapUV * shadowResolution) + 0.5f) / shadowResolution;
        float  zCompareTap = zReceiver + clamp(dot(dzDuv, snappedTap - projCoords.xy), -0.02f, 0.02f) - constBias;
        shadow += shadowMap.SampleCmpLevelZero(shadowSampler, float3(tapUV, cascadeIndex), zCompareTap);
    }

    return shadow / (float) pcfCount;
}

// KHR_materials_sheen: Charlie's cylindrical-fiber distribution with the
// cheaper Ashikhmin/Premoze visibility. The prefiltered environment is GGX,
// so its sheen term below is an approximation, not a Charlie convolution.
public float SheenCharlieBRDF(float3 N, float3 V, float3 L, float3 H, float roughness) {
    float alpha = max(roughness * roughness, 0.005f);
    float invAlpha = 1.0f / alpha;
    float NdotH = saturate(dot(N, H));
    float sin2h = saturate(1.0f - NdotH * NdotH);
    float distribution = (2.0f + invAlpha) * pow(max(sin2h, 1e-6f), 0.5f * invAlpha) / (2.0f * 3.14159265f);
    float NdotL = saturate(dot(N, L));
    float NdotV = saturate(dot(N, V));
    float visibility = 1.0f / (4.0f * max(NdotL + NdotV - NdotL * NdotV, 1e-4f));
    return distribution * visibility;
}

// Approximate hemispherical sheen albedo in place of a dedicated Charlie DFG
// LUT. Scale the base lobe before adding sheen; clearcoat remains on top.
public float SheenAlbedoScaling(float3 color, float roughness, float NdotV, float NdotL) {
    float grazing = max(1.0f - saturate(NdotV), 1.0f - saturate(NdotL));
    float energy = (0.25f + 0.35f * grazing * grazing) * (0.75f + 0.25f * saturate(roughness));
    return saturate(1.0f - max(color.r, max(color.g, color.b)) * energy);
}

public float3 SheenEnvironmentWeight(float3 color, float NdotV) {
    float grazing = 1.0f - saturate(NdotV);
    return color * (0.25f + 0.35f * grazing * grazing);
}

public float DistributionGGX(float3 N, float3 H, float roughness) {
    float r     = max(roughness, 0.001f);
    float a     = r * r;
    float a2    = a * a;
    float NdotH = saturate(dot(N, H));
    float denom = NdotH * NdotH * (a2 - 1.0f) + 1.0f;
    denom       = max(denom, 1e-6f);
    return a2 / (3.14159265f * denom * denom);
}

public float GeometrySchlickGGX(float NdotV, float roughness) {
    float k = pow(roughness + 1.0f, 2.0f) / 8.0f;
    return NdotV / max(NdotV * (1.0f - k) + k, 0.001f);
}

public float GeometrySmith(float3 N, float3 V, float3 L, float roughness) {
    return GeometrySchlickGGX(saturate(dot(N, V)), roughness) * GeometrySchlickGGX(saturate(dot(N, L)), roughness);
}

// KHR_materials_anisotropy: the authored direction is the axis of *increased*
// alpha roughness. The perpendicular axis keeps the material's base roughness.
// This is not the symmetric (1 +/- strength) approximation: at full strength
// alphaT becomes 1 even when the material roughness is zero.
public float2 AnisotropicAlphas(float roughness, float strength) {
    float alpha = max(roughness * roughness, 0.001f);
    return float2(lerp(alpha, 1.0f, saturate(strength) * saturate(strength)), alpha);
}

// RG: octahedral world-space direction; B: strength. Zero strength is all
// zeroes, so cleared pixels and non-anisotropic materials never need a tangent.
public float4 PackAnisotropy(float3 N, float3 direction, float strength) {
    if (strength <= 0.0f) {
        return float4(0.0f, 0.0f, 0.0f, 0.0f);
    }
    float3 T = OrthogonalTangent(N, direction);
    return float4(PackNormalOctahedron(T) * 0.5f + 0.5f, saturate(strength), 0.0f);
}

public float3 UnpackAnisotropy(float2 packedDirection, float3 N) {
    return OrthogonalTangent(N, UnpackNormalOctahedron(packedDirection * 2.0f - 1.0f));
}

// Burley/Heitz anisotropic GGX and height-correlated Smith visibility.
public float DistributionGGXAnisotropic(float3 N, float3 H, float3 T, float3 B, float2 alpha) {
    float3 h = float3(dot(T, H) / alpha.x, dot(B, H) / alpha.y, saturate(dot(N, H)));
    float d = max(dot(h, h), 1e-8f);
    return 1.0f / (3.14159265f * alpha.x * alpha.y * d * d);
}

public float VisibilityGGXAnisotropic(float3 N, float3 V, float3 L, float3 T, float3 B, float2 alpha) {
    float NdotV = saturate(dot(N, V));
    float NdotL = saturate(dot(N, L));
    if (NdotV <= 0.0f || NdotL <= 0.0f) {
        return 0.0f;
    }
    float lambdaV = NdotL * length(float3(alpha.x * dot(T, V), alpha.y * dot(B, V), NdotV));
    float lambdaL = NdotV * length(float3(alpha.x * dot(T, L), alpha.y * dot(B, L), NdotL));
    return 0.5f / max(lambdaV + lambdaL, 1e-6f);
}

public float3 SpecularGGX(float3 N, float3 V, float3 L, float3 H, float roughness, float3 F, float3 T, float3 B, float strength) {
    if (strength > 1.0f / 255.0f) {
        float2 alpha = AnisotropicAlphas(roughness, strength);
        return F * DistributionGGXAnisotropic(N, H, T, B, alpha) * VisibilityGGXAnisotropic(N, V, L, T, B, alpha);
    }
    float D = DistributionGGX(N, H, roughness);
    float G = GeometrySmith(N, V, L, roughness);
    return (D * G * F) / max(4.0f * saturate(dot(N, V)) * saturate(dot(N, L)), 0.001f);
}

// Khronos' bent-normal IBL direction. Keep this separate from the cubemap
// lookup so reflection probes can parallax-correct the direction before sampling.
public float3 AnisotropicReflection(float3 N, float3 V, float3 B, float roughness, float strength) {
    float3 R = reflect(-V, N);
    if (strength <= 1.0f / 255.0f) {
        return R;
    }
    float3 bent = SafeNormalize(cross(cross(B, V), B), N);
    float a = 1.0f - saturate(strength) * (1.0f - roughness);
    a *= a;
    a *= a;
    bent = SafeNormalize(lerp(bent, N, a), N);
    R = reflect(-V, bent);
    return SafeNormalize(lerp(R, bent, roughness * roughness), reflect(-V, N));
}

// The PMREM is isotropic. Five widely spaced lookups at its sharpest mip
// duplicate bright studio lights instead of stretching them continuously.
// Sample the already bent (and optionally parallax-corrected) direction once.
// A modest LOD bias towards the wide-axis roughness suppresses aliasing when
// the base roughness is near zero, without blurring the narrow axis all the
// way to sqrt(alphaT). The isotropic path retains its original LOD exactly.
public float3 SampleAnisotropicEnvironment(TextureCube<float4> environment, SamplerState sampler, float3 bentDirection,
                                            float roughness, float strength) {
    float baseRoughness = saturate(roughness);
    float effectiveRoughness = baseRoughness;
    if (strength > 1.0f / 255.0f) {
        float2 alpha = AnisotropicAlphas(baseRoughness, strength);
        effectiveRoughness = lerp(baseRoughness, sqrt(alpha.x), 0.4f);
    }
    return environment.SampleLevel(sampler, bentDirection, effectiveRoughness * 5.0f).rgb;
}

public float ClearcoatFresnel(float NdotV) {
    float f  = saturate(1.0f - NdotV);
    float f2 = f * f;
    return 0.04f + 0.96f * (f2 * f2 * f);
}

public float ClearcoatDirectSpecular(float3 N, float3 V, float3 L, float roughness) {
    float3 H    = SafeNormalize(V + L, N);
    float NdotL = saturate(dot(N, L));
    float NdotV = saturate(dot(N, V));
    float D     = DistributionGGX(N, H, roughness);
    float G     = GeometrySmith(N, V, L, roughness);
    float F     = ClearcoatFresnel(saturate(dot(H, V)));
    return (D * G * F) / max(4.0f * NdotV * NdotL, 0.001f) * NdotL;
}

public float3 FresnelSchlick(float cosTheta, float3 F0) {
    return F0 + (1.0 - F0) * pow(saturate(1.0 - cosTheta), 5.0);
}

public float3 FresnelSchlickRoughness(float cosTheta, float3 F0, float roughness) {
    return F0 + (max(float3(1.0f - roughness, 1.0f - roughness, 1.0f - roughness), F0) - F0) * pow(saturate(1.0f - cosTheta), 5.0f);
}

// --- KHR_materials_specular -------------------------------------------------

// ((1.5 - 1) / (1.5 + 1))^2, the dielectric reflectance of the default IOR
// that every non-extended material is shaded with.
public static const float kDielectricF0 = 0.04f;

// The extension's dielectric Fresnel: F0 is the (possibly tinted, possibly
// textured) dielectric reflectance and f90 its grazing value. Schlick's weight
// is shared with the metal lobe, which the extension leaves alone, so f90 = 1
// and the metal F0 reproduce FresnelSchlick exactly.
public float3 SpecularFresnel(float cosTheta, float3 f0, float f90) {
    return f0 + (float3(f90) - f0) * pow(saturate(1.0f - cosTheta), 5.0f);
}

// The roughness-aware ambient form: it lifts f90 towards the horizon rather
// than towards a mirror, and f90 = 1 reproduces FresnelSchlickRoughness.
public float3 SpecularFresnelRoughness(float cosTheta, float3 f0, float f90, float roughness) {
    float3 f90v = float3(f90) * (1.0f - roughness);
    return f0 + (max(f90v, f0) - f0) * pow(saturate(1.0f - cosTheta), 5.0f);
}

// Metals are unaffected by the extension: only the dielectric part of the
// lerped reflectance takes the authored grazing value, the metal part keeps
// Schlick's 1. One lobe means one f90, so blend it by metalness.
public float EffectiveF90(float f90, float metallic) {
    return lerp(1.0f, f90, 1.0f - metallic);
}

// One deviation from the extension's text is deliberate. It weights the
// diffuse lobe by (1 - max_value(dielectric_fresnel)), the scalar maximum of
// the *dielectric* Fresnel alone; the engine's energy split subtracts the
// Fresnel component-wise from the metalness-lerped F0 instead. The two agree
// wherever the reflectance is gray -- every material without the extension, and
// the extension's own defaults -- and differ only by the tint of an authored
// specular color, which stays inside the single-lobe approximation the
// metalness lerp already makes. Generalizing the existing expression keeps a
// material that declares the extension with default factors shading exactly as
// it did without it.

float3 EvalIridescenceSensitivity(float opd, float3 shift) {
    const float kPi = 3.14159265f;
    float phase = 2.0f * kPi * opd * 1.0e-9f;
    float phaseSq = phase * phase;
    float3 val = float3(5.4856e-13f, 4.4201e-13f, 5.2481e-13f);
    float3 pos = float3(1.6810e+06f, 1.7953e+06f, 2.2084e+06f);
    float3 var = float3(4.3278e+09f, 9.3046e+09f, 6.6121e+09f);
    float3 xyz = val * sqrt(2.0f * kPi * var) * cos(pos * phase + shift) * exp(-phaseSq * var);
    xyz.x += 9.7470e-14f * sqrt(2.0f * kPi * 4.5282e+09f) * cos(2.2399e+06f * phase + shift.x) * exp(-4.5282e+09f * phaseSq);
    xyz /= 1.0685e-7f;
    return float3(
        dot(float3(3.2404542f, -1.5371385f, -0.4985314f), xyz),
        dot(float3(-0.9692660f, 1.8760108f, 0.0415560f), xyz),
        dot(float3(0.0556434f, -0.2040259f, 1.0572252f), xyz)
    );
}

public float3 EvalIridescence(float outsideIor, float filmIor, float3 baseF0, float thicknessNm, float cosTheta1) {
    float sinTheta2Sq = pow(outsideIor / filmIor, 2.0f) * (1.0f - cosTheta1 * cosTheta1);
    float cosTheta2Sq = 1.0f - sinTheta2Sq;
    if (cosTheta2Sq < 0.0f) {
        return float3(1.0f, 1.0f, 1.0f);
    }
    float cosTheta2 = sqrt(cosTheta2Sq);

    float R0 = pow((filmIor - outsideIor) / (filmIor + outsideIor), 2.0f);
    float R12 = R0 + (1.0f - R0) * pow(saturate(1.0f - cosTheta1), 5.0f);
    float T121 = 1.0f - R12;

    float3 safeF0 = min(baseF0 + 0.0001f, float3(0.999f, 0.999f, 0.999f));
    float3 sqrtF0 = sqrt(safeF0);
    float3 baseIor = (1.0f + sqrtF0) / (1.0f - sqrtF0);
    float3 R1 = (baseIor - filmIor) / (baseIor + filmIor);
    R1 = R1 * R1;
    float3 R23 = R1 + (1.0f - R1) * pow(saturate(1.0f - cosTheta2), 5.0f);

    const float kPi = 3.14159265f;
    float phi12 = filmIor < outsideIor ? kPi : 0.0f;
    float phi21 = kPi - phi12;
    float3 phi23 = float3(
        baseIor.x < filmIor ? kPi : 0.0f,
        baseIor.y < filmIor ? kPi : 0.0f,
        baseIor.z < filmIor ? kPi : 0.0f
    );
    float3 phi = phi21.xxx + phi23;
    float opd = 2.0f * filmIor * thicknessNm * cosTheta2;

    float3 R123 = clamp(R12 * R23, 1.0e-5f, 0.9999f);
    float3 r123 = sqrt(R123);
    float3 Rs = (T121 * T121) * R23 / (1.0f - R123);
    float3 I = R12 + Rs;
    float3 Cm = Rs - T121;
    Cm *= r123;
    I += Cm * (2.0f * EvalIridescenceSensitivity(opd, phi));
    Cm *= r123;
    I += Cm * (2.0f * EvalIridescenceSensitivity(2.0f * opd, 2.0f * phi));
    return max(I, 0.0f);
}

public float GetDirectionalAlbedo(float NoX, float roughness, Texture2D brdfLUT, SamplerState clampSampler) {
    float2 envBRDF = brdfLUT.SampleLevel(clampSampler, float2(saturate(NoX), roughness), 0.0f).rg;
    return envBRDF.x + envBRDF.y;
}

public float GetAverageAlbedo(float roughness) {
    return 1.0f - roughness * (0.334f - roughness * 0.125f);
}

public float3 EvaluateSH(float3 N, float4 sh[9]) {
    float3 result = sh[0].xyz * 0.282095f + sh[1].xyz * -0.488603f * N.y + sh[2].xyz * 0.488603f * N.z + sh[3].xyz * -0.488603f * N.x +
                    sh[4].xyz * 1.092548f * N.x * N.y + sh[5].xyz * -1.092548f * N.y * N.z + sh[6].xyz * 0.315392f * (3.0f * N.z * N.z - 1.0f) +
                    sh[7].xyz * -1.092548f * N.x * N.z + sh[8].xyz * 0.546274f * (N.x * N.x - N.y * N.y);
    // The SH contains only the smooth lighting panorama. Compact HDR suns
    // have been promoted to scene-owned shadowed directional lights, not
    // packed into the unused w lanes or applied as unshadowed ambient.
    return max(result, float3(0.0f, 0.0f, 0.0f));
}

public float3 BoxParallaxCorrection(float3 posWS, float3 R, float3 boxMin, float3 boxMax, float3 probePos) {
    float3 eps  = float3(0.1f, 0.1f, 0.1f);
    float3 bMin = boxMin - eps;
    float3 bMax = boxMax + eps;

    float3 invR                = 1.0f / max(abs(R), 0.00001f) * sign(R);
    float3 t1                  = (bMax - posWS) * invR;
    float3 t2                  = (bMin - posWS) * invR;
    float3 tMax                = max(t1, t2);
    float distance             = min(min(tMax.x, tMax.y), tMax.z);
    float3 intersectPositionWS = posWS + R * distance;
    return normalize(intersectPositionWS - probePos);
}

public float3 IntegrateEdgeVector(float3 v1, float3 v2) {
    float x              = dot(v1, v2);
    float y              = abs(x);
    float a              = 0.8543985 + (0.4965155 + 0.0145206 * y) * y;
    float b              = 3.4175940 + (4.1616724 + y) * y;
    float v              = a / b;
    float theta_sintheta = (x > 0.0) ? v : 0.5 * rsqrt(max(1.0 - x * x, 1e-7)) - v;
    return cross(v1, v2) * theta_sintheta;
}

public float3 LTC_Evaluate(float3 N, float3 V, float3 P, float3x3 Minv, float4 points[4], bool twoSided) {
    float3 T1, T2;
    float3 proj = V - N * dot(V, N);
    float lenProj = length(proj);
    if (lenProj < 1e-5f || lenProj != lenProj || lenProj > 1e10f) {
        float3 up = abs(N.y) < 0.999f ? float3(0.0f, 1.0f, 0.0f) : float3(0.0f, 0.0f, 1.0f);
        proj = cross(up, N);
        lenProj = length(proj);
        if (lenProj < 1e-5f)
            return float3(0.0f, 0.0f, 0.0f);
    }
    T1 = proj / lenProj;
    T2 = cross(N, T1);
    float3x3 R = float3x3(T1, T2, N);

    float3 L[5];
    L[0] = mul(Minv, mul(R, points[0].xyz - P));
    L[1] = mul(Minv, mul(R, points[1].xyz - P));
    L[2] = mul(Minv, mul(R, points[2].xyz - P));
    L[3] = mul(Minv, mul(R, points[3].xyz - P));

    int n = 0;
    float3 clipped[5];

    [unroll]
    for (int i = 0; i < 4; ++i) {
        float3 v1 = L[i];
        float3 v2 = L[(i + 1) % 4];

        if (v1.z > 0.0) {
            clipped[n++] = v1;
        }
        if ((v1.z > 0.0 && v2.z < 0.0) || (v1.z < 0.0 && v2.z > 0.0)) {
            float t      = v1.z / (v1.z - v2.z);
            clipped[n++] = lerp(v1, v2, t);
        }
    }

    if (n < 3)
        return float3(0, 0, 0);
    [unroll]
    for (int j = 0; j < n; ++j) {
        clipped[j] = normalize(clipped[j]);
    }
    float3 sum = float3(0, 0, 0);
    sum += IntegrateEdgeVector(clipped[0], clipped[1]);
    sum += IntegrateEdgeVector(clipped[1], clipped[2]);
    if (n >= 4)
        sum += IntegrateEdgeVector(clipped[2], clipped[3]);
    if (n == 5)
        sum += IntegrateEdgeVector(clipped[3], clipped[4]);

    sum = twoSided ? abs(sum) : max(float3(0, 0, 0), sum);
    return sum;
}

public float2 RaymarchSSR(float3 worldPos, float3 startPosWS, float3 dirWS, float3 N, out float confidence, out float debugValue, Texture2D<float> texDepth,
                          SamplerState pointSampler, float4x4 viewProj, float4 camPos, float4x4 invViewProj) {
    debugValue = 0.0f;

    const float maxDistance = 30.0f;
    float3 endPosWS         = startPosWS + dirWS * maxDistance;

    float4 startClip = mul(viewProj, float4(startPosWS, 1.0f));
    float4 endClip   = mul(viewProj, float4(endPosWS, 1.0f));

    if (endClip.w < 0.4f) {
        float t  = (0.4f - startClip.w) / (endClip.w - startClip.w);
        endPosWS = lerp(startPosWS, endPosWS, t);
        endClip  = mul(viewProj, float4(endPosWS, 1.0f));
    }

    float invW_start = 1.0f / startClip.w;
    float invW_end   = 1.0f / endClip.w;

    float3 startNDC = startClip.xyz * invW_start;
    float3 endNDC   = endClip.xyz * invW_end;

    float2 startUV = startNDC.xy * 0.5f + 0.5f;
    float2 endUV   = endNDC.xy * 0.5f + 0.5f;

    float2 uv_w_start = startUV * invW_start;
    float2 uv_w_end   = endUV * invW_end;

    float ndc_z_start = startNDC.z;
    float ndc_z_end   = endNDC.z;

    float2 deltaUV = endUV - startUV;

    uint dw, dh;
    texDepth.GetDimensions(dw, dh);
    float2 screenPixels = abs(deltaUV * float2(dw, dh));

    float maxPixelDist = max(screenPixels.x, screenPixels.y);
    float stepCount    = clamp(maxPixelDist / 3.0f, 16.0f, 64.0f);

    float invW_step  = (invW_end - invW_start) / stepCount;
    float2 uv_w_step = (uv_w_end - uv_w_start) / stepCount;
    float ndc_z_step = (ndc_z_end - ndc_z_start) / stepCount;

    uint2 pixelPos = uint2(startUV * float2(dw, dh));
    float dither   = GetStableWeylNoise(pixelPos, 0.0f);

    float startOffset   = 1.2f + dither;
    float current_invW  = invW_start + invW_step * startOffset;
    float2 current_uv_w = uv_w_start + uv_w_step * startOffset;

    confidence = 0.0f;

    [loop]
    for (int i = 0; i < 64; ++i) {
        if (i >= int(stepCount))
            break;

        float2 currentUV = current_uv_w / current_invW;

        if (any(currentUV < 0.0f) || any(currentUV > 1.0f))
            break;

        float sampledDepth = texDepth.SampleLevel(pointSampler, currentUV, 0).r;
        if (sampledDepth >= 1.0f) {
            debugValue = float(i) / stepCount;
            current_invW += invW_step;
            current_uv_w += uv_w_step;
            continue;
        }

        // NDC depth of the ray sample. The buffer is unbanded now, so the two
        // sides of the comparison below are in the same space.
        float rayDepth = ndc_z_start + ndc_z_step * (float(i) + dither);

        float3 currentWS = ReconstructWorldPos(currentUV, rayDepth, invViewProj);
        float3 sampledWS = ReconstructWorldPos(currentUV, sampledDepth, invViewProj);

        float rayDist    = length(currentWS - camPos.xyz);
        float sampleDist = length(sampledWS - camPos.xyz);
        float thickness  = rayDist - sampleDist;

        float bias = 0.03f + rayDist * 0.002f;

        if (thickness >= bias && thickness < 2.0f) {
            float t_start = max(0.0f, (float(i) + dither) / stepCount);
            float t_end   = (float(i) + 1.0f + dither) / stepCount;

            float t_mid   = 0.0f;
            float2 mid_uv = 0.0f;

            [unroll(4)]
            for (int b = 0; b < 4; ++b) {
                t_mid = (t_start + t_end) * 0.5f;

                float mid_invW  = invW_start + (invW_end - invW_start) * t_mid;
                float2 mid_uv_w = uv_w_start + (uv_w_end - uv_w_start) * t_mid;

                mid_uv = mid_uv_w / mid_invW;

                float midRayDepth = ndc_z_start + (ndc_z_end - ndc_z_start) * t_mid;

                float3 mid_ws = ReconstructWorldPos(mid_uv, midRayDepth, invViewProj);

                float midDepth      = texDepth.SampleLevel(pointSampler, mid_uv, 0).r;
                float3 midSampledWS = ReconstructWorldPos(mid_uv, midDepth, invViewProj);

                float midRayDist    = length(mid_ws - camPos.xyz);
                float midSampleDist = length(midSampledWS - camPos.xyz);

                if (midRayDist >= midSampleDist) {
                    t_end = t_mid;
                } else {
                    t_start = t_mid;
                }
            }

            float finalDepth = texDepth.SampleLevel(pointSampler, mid_uv, 0).r;
            float final_invW = invW_start + (invW_end - invW_start) * t_mid;

            float finalRayDepth = ndc_z_start + (ndc_z_end - ndc_z_start) * t_mid;

            float3 mid_ws         = ReconstructWorldPos(mid_uv, finalRayDepth, invViewProj);
            float3 finalSampledWS = ReconstructWorldPos(mid_uv, finalDepth, invViewProj);
            float finalRayDist    = length(mid_ws - camPos.xyz);
            float finalSampleDist = length(finalSampledWS - camPos.xyz);

            float distFromStart      = length(mid_ws - startPosWS);
            float heightAboveSurface = dot(mid_ws - worldPos, N);

            if (heightAboveSurface > 0.05f && abs(finalRayDist - finalSampleDist) < 0.25f) {
                float distanceFade = saturate(1.0f - distFromStart / maxDistance);
                confidence         = distanceFade * distanceFade;

                float2 edgeFactor = smoothstep(0.0f, 0.08f, mid_uv) * smoothstep(1.0f, 0.92f, mid_uv);
                confidence *= edgeFactor.x * edgeFactor.y;

                debugValue = float(i) / stepCount;
                return mid_uv;
            }
        }

        debugValue = float(i) / stepCount;
        current_invW += invW_step;
        current_uv_w += uv_w_step;
    }
    return float2(0.0f, 0.0f);
}


public float3 SampleGGX_VNDF(float3 V_local, float2 alpha, float2 u) {
    // Dupuy & Benyoub (2023) + Eto & Tokuyoshi (2023) Bounded VNDF.
    // Bounds sampling to the visible-normal spherical cap around the stretched
    // view vector — no rejection, no ad-hoc remapping (Heitz 2018). Converges
    // faster at high roughness and grazing angles. Kept for future reflection use.
    return ImportanceSampleVNDF(V_local, alpha, u);
}

public float3 SampleGGX_VNDF(float3 V_local, float alpha, float2 u) {
    return SampleGGX_VNDF(V_local, float2(alpha), u);
}

public float3 EvaluateVNDFWeight(float NdotV, float NdotL, float VdotH, float roughness, float3 F0) {
    float G2_over_G1V = GeometrySchlickGGX(NdotL, roughness);
    float3 F          = FresnelSchlick(VdotH, F0);
    return F * G2_over_G1V;
}

// Matches kAtlasNearPlane in src/Render/Features/ShadowAtlas.cpp.
public static const float kShadowAtlasNearPlane = 0.05f;

// Pick a point-light ShadowAtlas cube face in Vulkan layer order (+X,-X,+Y,-Y,+Z,-Z).
// Always pass the same biased receiver point that will be projected through tile.viewProj
// so normal-offset points never select one face and project past the edge of its frustum.
[ForceInline]
public uint SelectShadowAtlasFace(float3 lightToPos) {
    float3 ar = abs(lightToPos);
    if (ar.x >= ar.y && ar.x >= ar.z) {
        return (lightToPos.x > 0.0f) ? 0u : 1u;
    } else if (ar.y >= ar.z) {
        return (lightToPos.y > 0.0f) ? 2u : 3u;
    } else {
        return (lightToPos.z > 0.0f) ? 4u : 5u;
    }
}

// Convert positive linear view depth from a ShadowAtlas perspective matrix
// (CreatePerspective: near = kShadowAtlasNearPlane, far = max(range, 2 * near))
// into Vulkan [0, 1] NDC depth.
[ForceInline]
public float ShadowAtlasLinearToNdcDepth(float viewDepth, float nearPlane, float farPlane) {
    float safeFar = max(farPlane, nearPlane * 2.0f);
    float safeD   = max(viewDepth, nearPlane * 1.01f);
    return (safeFar * (safeD - nearPlane)) / (safeD * (safeFar - nearPlane));
}

// Compute a receiver normal offset and exact biased NDC comparison depth in world units.
// Flat NDC depth bias explodes on non-reversed perspective maps with near = 0.05m
// (e.g. bias 0.003 at 5m shifts ~1.15m toward the light).
[ForceInline]
public float ShadowAtlasBiasedNdcDepth(float viewDepth, float tileTexels, float nDotL, float range) {
    float texelWorld = (2.0f * viewDepth) / max(tileTexels, 1.0f);
    float ndl        = max(nDotL, 1e-3f);
    float slope      = min(sqrt(max(0.0f, 1.0f - ndl * ndl)) / ndl, 3.0f);
    float worldBias  = max(0.008f, texelWorld * (0.50f + 0.75f * slope));
    float farPlane   = max(range, kShadowAtlasNearPlane * 2.0f);
    return ShadowAtlasLinearToNdcDepth(viewDepth - worldBias, kShadowAtlasNearPlane, farPlane);
}

// Clamp an atlas UV strictly inside its tile center range so hardware bilinear
// filtering and PCF taps never bleed across adjacent tiles (atlas packs with 0 gutter).
[ForceInline]
public float2 ClampShadowAtlasUv(float2 tileOrigin, float tileScale, float2 tileUv, float2 atlasDim) {
    float2 invAtlas = 1.0f / max(atlasDim, float2(1.0f, 1.0f));
    float2 halfPx   = 0.5f * invAtlas;
    float2 minUv    = tileOrigin + halfPx;
    float2 maxUv    = max(minUv, tileOrigin + float2(tileScale, tileScale) - halfPx);
    return clamp(tileOrigin + saturate(tileUv) * tileScale, minUv, maxUv);
}

// Evaluate a punctual light's ShadowAtlas visibility with face-consistent normal bias,
// tile-clamped 4-tap RGSS PCF (noise-free without a denoiser), and linear-distance depth bias.
[ForceInline]
public float SampleShadowAtlasPCF(Light light, float3 worldPos, float3 N, float nDotL,
                                  Texture2D<float> shadowAtlas, SamplerComparisonState shadowSampler,
                                  StructuredBuffer<ShadowTile> shadowTiles, uint2 atlasDim) {
    if (light.shadowTileBase < 0 || atlasDim.x <= 1u || atlasDim.y <= 1u)
        return 1.0f;

    float  distToLight = length(worldPos - light.position);
    float  normalBias  = clamp(distToLight * 0.004f, 0.01f, 0.05f);
    float3 biasedPos   = worldPos + N * normalBias;

    uint face = 0u;
    if (light.type == LightType::Point || light.outerConeCos <= -0.5f) {
        face = SelectShadowAtlasFace(biasedPos - light.position);
    }

    ShadowTile tile = shadowTiles[light.shadowTileBase + face];
    if (tile.uvScale <= 0.0f)
        return 1.0f;

    float4 sPos = mul(tile.viewProj, float4(biasedPos, 1.0f));
    if (sPos.w <= kShadowAtlasNearPlane * 0.5f)
        return 1.0f;

    float2 tileUv     = sPos.xy / sPos.w * 0.5f + 0.5f;
    if (any(tileUv < 0.0f) || any(tileUv > 1.0f))
        return 1.0f;

    float2 fAtlasDim  = float2(atlasDim);
    float  tileTexels = max(tile.uvScale * fAtlasDim.x, 1.0f);
    float  zCompare   = ShadowAtlasBiasedNdcDepth(sPos.w, tileTexels, nDotL, max(light.range, 0.001f));

    // Noise-free 4-tap rotated grid around the projected point, clamped strictly inside this tile.
    static const float2 kRgssOffsets[4] = {
        float2(-0.375f, -0.875f),
        float2( 0.875f, -0.375f),
        float2(-0.875f,  0.375f),
        float2( 0.375f,  0.875f),
    };
    float2 invTile = float2(1.0f / tileTexels, 1.0f / max(tile.uvScale * fAtlasDim.y, 1.0f));
    float  vis     = 0.0f;
    [unroll]
    for (int i = 0; i < 4; ++i) {
        float2 tapUv = ClampShadowAtlasUv(tile.uvOrigin, tile.uvScale, tileUv + kRgssOffsets[i] * invTile, fAtlasDim);
        vis += shadowAtlas.SampleCmpLevelZero(shadowSampler, tapUv, zCompare);
    }
    return vis * 0.25f;
}
