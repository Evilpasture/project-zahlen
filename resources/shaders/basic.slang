import common;
import forward_oit;
import material_model;
import math.transform;
import pbr_helpers;

struct PSOutput {
    float4 color : SV_Target0;
    float2 velocity : SV_Target1;
    float4 normalRoughness : SV_Target2;
    // Baked-light ownership, not a shading input. Res_BakedMask is an R8_UINT
    // bitfield and lighting.slang is its only consumer:
    //   bit 0 - a bake supplied this pixel's diffuse ambient,
    //   bit 1 - that bake owns static *direct* light as well.
    // Two bits, because the bakes differ in reach: a VRAD lightmap holds direct
    // and indirect light, a leaf ambient cube holds indirect only. A prop rides
    // the cube, so it must keep its live sun while still not being given the
    // analytic SH ambient a second time.
    uint bakedMask : SV_Target3;
};

SceneGeometryVertex BuildSceneGeometryPayload<bool withMotion>(
    uint vertexId, uint instanceId, out float4 worldPos, out float4 activeVPPos
) {
    uint instId       = (obj.instanceId != 4294967295u) ? obj.instanceId : instanceId;
    InstanceData inst = scene.g_instances[instId];

    SceneGeometryVertex output = inst.EvaluateVertex<withMotion>(inst.fetchRasterIndex(vertexId), worldPos);
    output.instanceId = instId;
    float4x4 activeVP = inst.isViewmodel ? scene.frame.viewmodelViewProj : scene.frame.viewProj;
    activeVPPos = inst.BandedClipDepth(mul(activeVP, worldPos));
    return output;
}

[shader("vertex")]
ShadowGeometryOutput VSMainShadow(uint vertexId: SV_VulkanVertexID, uint instanceId: SV_VulkanInstanceID, uint viewId: SV_ViewID) {
    float4 worldPos, activeVPPos;
    SceneGeometryVertex p = BuildSceneGeometryPayload<false>(vertexId, instanceId, worldPos, activeVPPos);
    p.pos = mul(scene.frame.lightSpaceMatrices[min(viewId, 3u)], worldPos);
    return PackShadowOutput(p);
}

[shader("vertex")]
GBufferGeometryOutput VSMain(uint vertexId: SV_VulkanVertexID, uint instanceId: SV_VulkanInstanceID) {
    float4 worldPos, activeVPPos;
    SceneGeometryVertex p = BuildSceneGeometryPayload<true>(vertexId, instanceId, worldPos, activeVPPos);
    p.pos      = activeVPPos;
    return PackGBufferOutput(p);
}

[shader("vertex")]
ForwardGeometryOutput VSMainForward(uint vertexId: SV_VulkanVertexID, uint instanceId: SV_VulkanInstanceID) {
    float4 worldPos, activeVPPos;
    SceneGeometryVertex p = BuildSceneGeometryPayload<false>(vertexId, instanceId, worldPos, activeVPPos);
    p.pos      = activeVPPos;
    return PackForwardOutput(p);
}

[shader("vertex")]
EmissiveGeometryOutput VSMainEmissive(uint vertexId: SV_VulkanVertexID, uint instanceId: SV_VulkanInstanceID) {
    float4 worldPos, activeVPPos;
    SceneGeometryVertex p = BuildSceneGeometryPayload<false>(vertexId, instanceId, worldPos, activeVPPos);
    p.pos      = activeVPPos;
    return PackEmissiveOutput(p);
}

void PSShadow(ShadowGeometryOutput input) {
    MaterialSampleInputs material = MakeMaterialInputs(input.uv, input.color, input.materialIndices, input.samplerCodes,
                                                        input.baseColorFactor, float4(1.0f), input.pbrFactors, input.alphaMode);
    ConfigureSceneMaterial(material, input.uv1, input.instanceId);
    float4 albedo = SampleMaterialAlbedo<StandardPBRMaterial>(material);
    if (RejectMaskedAlpha(material, albedo.a)) {
        discard;
    }
}

// KHR_materials_specular: the fragment's dielectric response, resolved from
// the instance's authored factors plus the one texture slot the material
// layout has left for the extension. That slot holds specularTexture.a and/or
// specularColorTexture.rgb depending on the mode the importer picked; the
// color half is sRGB-encoded and already decoded by the sampler.
struct DielectricResponse {
    float3 f0;  // dielectric reflectance, already clamped and scaled
    float  f90; // grazing reflectance (the extension's specularFactor)
};

DielectricResponse ResolveDielectricResponse(InstanceData inst, float2 uv, float2 uv1, uint instanceId) {
    float3 color  = inst.specularColorFactor;
    float  factor = inst.specularFactor;
    if (inst.specularTexIndex != 0xFFFFu) {
        uint2  codes = uint2(inst.samplerCodes0, inst.samplerCodes1);
        float4 texel = SampleMaterialTexture(
            inst.specularTexIndex, SceneTextureUV(uv, uv1, instanceId, kSamplerSpecular), codes, kSamplerSpecular
        );
        // Mode 1 binds specularTexture.a alone, mode 2 specularColorTexture.rgb
        // alone; anything unmapped keeps its authored factor. The unused half
        // is never read as data, as the extension's texture definition asks.
        if (inst.specularTextureMode != 1u) {
            color *= texel.rgb;
        }
        if (inst.specularTextureMode != 2u) {
            factor *= texel.a;
        }
    }

    // transmissionIor is the authored KHR_materials_ior for every material,
    // transmitting or not: the importer writes it unconditionally and defaults
    // it to 1.5, so it is the right source for eta here. volumeParams() is not
    // -- it substitutes 1.5 for any opaque material, which is exactly the case
    // this extension changes.
    float ior = max(inst.transmissionIor, 1.0f);
    float eta = (ior - 1.0f) / (ior + 1.0f);

    DielectricResponse response;
    // The extension clamps the IOR reflectance to 1 *before* applying the
    // factor: the factor scales the response, it is not a reflectance itself.
    response.f0  = min(float3(eta * eta) * color, float3(1.0f)) * factor;
    response.f90 = factor;
    return response;
}

PSOutput PSMain(GBufferGeometryOutput input, bool isFrontFace: SV_IsFrontFace) {
    PSOutput output;
    MaterialSampleInputs material = MakeMaterialInputs(input.uv, input.color, input.materialIndices, input.samplerCodes,
                                                        input.baseColorFactor, float4(0.0f), input.pbrFactors, input.alphaMode);
    ConfigureSceneMaterial(material, input.uv1, input.instanceId);
    float4 albedo = SampleMaterialAlbedo<StandardPBRMaterial>(material);
    if (RejectMaskedAlpha(material, albedo.a)) {
        discard;
    }

    if (material.isUnlit) {
        // KHR_materials_unlit uses only baseColorFactor * baseColorTexture *
        // vertex color. Emission, normals, PBR and AO are not shading inputs.
        // Keep the depth/velocity in the opaque G-buffer so glass can sample
        // this surface in the subsequent opaque scene copy.
        float3 safeNormal = SafeNormalize(input.normal, float3(0.0f, 1.0f, 0.0f));
        output.color           = albedo;
        output.normalRoughness = float4(PackNormalOctahedron(safeNormal) * 0.5f + 0.5f, 1.0f, 0.0f);
        // Unlit materials never consume ambient or direct light, so they own
        // neither bit.
        output.bakedMask       = 0u;
    } else {
        // The masked pass used a higher floor than opaque or translucent scene
        // fragments. Keep the floor in the sampling input, not the material type.
        float3 N = normalize(input.normal);
        float3 T = OrthogonalTangent(N, input.tangent.xyz);
        float3 B = cross(N, T) * (input.tangent.w < 0.0f ? -1.0f : 1.0f);
        // glTF double-sided lighting reverses the *entire* shading frame on a
        // backface. Flipping N before computing B would leave the normal-map X
        // axis unflipped; flip all three axes after constructing the front frame.
        float facing = isFrontFace ? 1.0f : -1.0f;
        material.roughnessFloor     = input.alphaMode == 1 ? 0.045f : 0.001f;
        material.hasTangent         = any(input.tangent.xyz);
        material.geometricNormal    = N * facing;
        material.tangentDirection   = T * facing;
        material.bitangentDirection = B * facing;
        SurfaceInteraction surface = EvaluateMaterial<StandardPBRMaterial>(material, albedo, float3(0.0f));
        // Baked surfaces keep their real G-buffer albedo: zeroing it deleted the
        // diffuse response of every dynamic light, so flashlights and entities
        // could only leave specular on a lightmapped wall. What tells the
        // deferred pass to skip its analytic ambient instead is the ownership
        // bit below, not a mutilated albedo: the lightmap already contains the
        // map's static ambient, and PSEmissive adds it back verbatim.
        // Opaque G-buffer alpha is otherwise unused after alpha testing. Carry
        // the optional image-based reflection scale there, modulated by the
        // base-color texture alpha only when the material requests that mask.
        float environmentReflectionScale = 1.0f;
        if (input.instanceId != 0xFFFFFFFFu) {
            const InstanceData instance = scene.g_instances[input.instanceId];
            if (instance.hasEnvironmentReflection) {
                environmentReflectionScale = saturate(instance.environmentReflectionFactor) *
                                    (instance.environmentReflectionUsesAlphaMask ? saturate(albedo.a) : 1.0f);
            }
        }
        output.color           = float4(surface.albedo, environmentReflectionScale);
        float2 packedNormal    = PackNormalOctahedron(surface.normal) * 0.5f + 0.5f;
        output.normalRoughness = float4(packedNormal, surface.roughness, surface.metallic);
        // The instance flags are exactly the cases in which PSEmissive's
        // additive overlay resolves to a non-zero baked ambient for this pixel:
        // a VRAD atlas lookup, or the leaf ambient cube that stands in for one.
        // Both already carry the map's static sky and bounce, so both withhold
        // the deferred pass's analytic SH ambient; only the atlas also holds
        // direct light, so only it claims the second bit.
        uint bakedBits = 0u;
        if (input.instanceId != 0xFFFFFFFFu) {
            const InstanceData instance = scene.g_instances[input.instanceId];
            const bool         lightmap = instance.hasBakedIrradiance;
            const bool         anyBake  = lightmap || instance.hasAmbientCube;
            bakedBits                   = (lightmap ? 2u : 0u) | (anyBake ? 1u : 0u);
        }
        output.bakedMask       = bakedBits;
    }

    float currW    = max(input.currClip.w, 0.0001f);
    float prevW    = max(input.prevClip.w, 0.0001f);
    float2 ndcCurr = input.currClip.xy / currW;
    float2 ndcPrev = input.prevClip.xy / prevW;

    output.velocity = (ndcCurr - ndcPrev) * 0.5f;

    return output;
}

struct ForwardFragmentTerms {
    float3 layerRgb;
    float3 layerTrans;
    float  coverage;
    float  transRoughness;
    float2 refractOffset;
    float3 shadingNormal;
    float3 tint;
    float  volumeThicknessM;
    float  transmission;
    float  ior;
    float  roughness;
    float  metallic;
    uint   nodeFlags;
};

float3 RgbMix(float3 base, float3 layer, float3 rgbAlpha) {
    float3 w = max(rgbAlpha, 0.0f);
    float wMax = min(max(w.r, max(w.g, w.b)), 1.0f);
    return (1.0f - wMax) * base + w * layer;
}

ForwardFragmentTerms ShadeTransmissionTerms(ForwardGeometryOutput input, float3 N, float4 albedoRGBA, float3 emissive, bool isFrontFace) {
    if (!isFrontFace) {
        N = -N;
    }

    float3 albedo = albedoRGBA.rgb;
    float2 screenUV = input.pos.xy / max(scene.frame.screenResolution, float2(1.0f, 1.0f));
    float3 worldPos = ReconstructWorldPos(screenUV, input.pos.z, scene.frame.invViewProj);
    float  viewDepth = max(mul(scene.frame.unjitteredViewProj, float4(worldPos, 1.0f)).w, scene.frame.nearZ);

    uint4 indices = input.materialIndices;
    if (indices.y != 2u) {
        float3 mapN = SampleMaterialTexture(indices.y, SceneTextureUV(input.uv, input.uv1, input.instanceId, kSamplerNormal), input.samplerCodes, kSamplerNormal).rgb * 2.0f - 1.0f;
        // Account for rotated/mirrored UVs before reconstructing the tangent frame.
        MaterialSampleInputs normalInput = MakeMaterialInputs(input.uv, input.color, indices, input.samplerCodes,
                                                               input.baseColorFactor, input.emissiveFactor, input.pbrFactors, 0u);
        ConfigureSceneMaterial(normalInput, input.uv1, input.instanceId);
        mapN = TransformNormalSample(mapN, normalInput, kSamplerNormal);
        N = PerturbNormal(N, mapN, input.volumeParams.w, worldPos,
                          SceneTextureUV(input.uv, input.uv1, input.instanceId, kSamplerNormal));
    }

    float3 V = SafeNormalize(scene.frame.camPos.xyz - worldPos, N);
    float NdotV = saturate(dot(N, V));

    float4 pbr = SampleMaterialTexture(indices.z, SceneTextureUV(input.uv, input.uv1, input.instanceId, kSamplerPbr), input.samplerCodes, kSamplerPbr);
    float roughness = max((indices.z == 0u ? 1.0f : pbr.g) * input.pbrFactors.y, 0.001f);
    float metallic  = saturate((indices.z == 0u ? 1.0f : pbr.b) * input.pbrFactors.x);
    float occlusion = 1.0f;
    InstanceData inst = scene.g_instances[input.instanceId];
    if (inst.occlusionTexIndex != 0xFFFFu) {
        float occTex = SampleMaterialTexture(inst.occlusionTexIndex, SceneTextureUV(input.uv, input.uv1, input.instanceId, kSamplerOcclusion), input.samplerCodes, kSamplerOcclusion).r;
        occlusion = lerp(1.0f, occTex, saturate(inst.occlusionStrength));
    }

    float4 params = input.transmissionParams;
    uint4 tex = input.transmissionTextures;
    float iridescence = saturate(params.y);
    if (tex.y != 0xFFFFu) {
        iridescence *= SampleMaterialTexture(tex.y, SceneTextureUV(input.uv, input.uv1, input.instanceId, kSamplerIridescence), input.samplerCodes, kSamplerIridescence).r;
    }
    float thicknessNm = params.z;
    if (tex.x != 0xFFFFu) {
        float g = SampleMaterialTexture(tex.x, SceneTextureUV(input.uv, input.uv1, input.instanceId, kSamplerFilmThickness), input.samplerCodes, kSamplerFilmThickness).g;
        thicknessNm = lerp(params.w, params.z, g);
    }

    float ior = max(input.volumeParams.y, 1.0f);
    float eta = (ior - 1.0f) / (ior + 1.0f);
    // KHR_materials_specular replaces the dielectric reflectance the IOR
    // implies and carries the grazing value the plain Schlick form cannot:
    // f90 is the material's reflectance at 90 degrees, not 1.
    float3 dielectricF0 = float3(eta * eta);
    float  f90          = 1.0f;
    if (inst.hasSpecularResponse) {
        DielectricResponse response = ResolveDielectricResponse(inst, input.uv, input.uv1, input.instanceId);
        dielectricF0                = response.f0;
        f90                         = response.f90;
    }
    float3 F0     = lerp(dielectricF0, albedo, metallic);
    float  f90Sum = EffectiveF90(f90, metallic);
    // A metal reflects rather than transmitting; at IOR 1 the dielectric
    // component alone has no index boundary and must not reflect air.
    float3 F = (ior > 1.0f || metallic > 0.0f) ? SpecularFresnelRoughness(NdotV, F0, f90Sum, roughness) : float3(0.0f);
    if (iridescence > 0.0f && thicknessNm > 0.0f) {
        float3 film = EvalIridescence(1.0f, 1.3f, F0, thicknessNm, NdotV);
        F = lerp(F, film, iridescence);
    }
    F = saturate(F);

    float thickness = max(input.volumeParams.x * input.volumeParams.z, 0.0f);
    if (tex.z != 0xFFFFu) {
        thickness *= SampleMaterialTexture(tex.z, SceneTextureUV(input.uv, input.uv1, input.instanceId, kSamplerVolumeThickness), input.samplerCodes, kSamplerVolumeThickness).g;
    }
    float2 refractOffset = float2(0.0f, 0.0f);
    if (thickness > 1.0e-5f) {
        float3 bent = refract(-V, N, isFrontFace ? (1.0f / ior) : ior);
        if (dot(bent, bent) > 1.0e-6f) {
            float3 exitPos = worldPos + normalize(bent) * thickness;
            float4 clip = mul(scene.frame.viewProj, float4(exitPos, 1.0f));
            if (clip.w > 0.1f) {
                float2 targetUV = saturate(clip.xy / clip.w * 0.5f + 0.5f);
                refractOffset = clamp(targetUV - screenUV, float2(-0.08f, -0.08f), float2(0.08f, 0.08f));
            }
        }
    }

    // A zero-thickness (thin-walled) surface still scatters transmitted light.
    // No index boundary at IOR 1 means no microfacet refraction, at any roughness.
    float transRoughness = roughness * saturate(2.0f * (ior - 1.0f));
    float transmission = saturate(params.x);
    if (tex.w != 0xFFFFu) {
        transmission *= SampleMaterialTexture(tex.w, SceneTextureUV(input.uv, input.uv1, input.instanceId, kSamplerTransmission),
                                              input.samplerCodes, kSamplerTransmission).r;
    }

    float3 T = OrthogonalTangent(N, input.tangent.xyz);
    float3 B = cross(N, T) * (input.tangent.w < 0.0f ? -1.0f : 1.0f);
    float4 aniso = SampleMaterialAnisotropy(N, T, B, SceneTextureUV(input.uv, input.uv1, input.instanceId, kSamplerAnisotropy), input.anisotropyParams, input.anisotropyTexIndex, input.samplerCodes);
    float3 anisotropicT = aniso.z > 0.0f ? UnpackAnisotropy(aniso.xy, N) : T;
    float3 anisotropicB = cross(N, anisotropicT);
    float3 R = AnisotropicReflection(N, V, anisotropicB, roughness, aniso.z);
    float3 R_corr = BoxParallaxEnvDir(worldPos, R, scene.frame.probeMin, scene.frame.probeMax, scene.frame.probePos);
    float2 envBRDF = scene.brdfLUT.SampleLevel(scene.clampSampler, float2(NdotV, roughness), 0.0f).rg;
    float3 FssEss = F0 * envBRDF.x + float3(f90Sum) * envBRDF.y;
    if (iridescence > 0.0f && thicknessNm > 0.0f) {
        FssEss = lerp(FssEss, F, iridescence);
    }
    float3 specularIBL = SampleAnisotropicEnvironment(scene.prefilteredMap, scene.clampSampler, R_corr, roughness, aniso.z) *
                         scene.frame.ambientExposure * FssEss * occlusion;

    // Direct sun specular + non-transmitted diffuse.
    float diffuseScale = 1.0f - transmission;
    float3 directLit = float3(0.0f);
    float3 sunRadiance = scene.frame.sunRadiance.xyz;
    float3 L_sun = SafeNormalize(scene.frame.lightDir.xyz, N);
    float  NdotLs = max(dot(N, L_sun), 0.0f);
    if (NdotLs > 0.0f && any(sunRadiance > 0.0f)) {
        float3 H_sun = SafeNormalize(V + L_sun, N);
        float3 F_sun = SpecularFresnel(saturate(dot(H_sun, V)), F0, f90Sum);
        float3 specSun = SpecularGGX(N, V, L_sun, H_sun, roughness, F_sun, anisotropicT, anisotropicB, aniso.z);
        float3 kD_sun = (float3(1.0f) - F_sun) * (1.0f - metallic) * diffuseScale;
        directLit += (kD_sun * albedo * (1.0f / 3.14159265f) + specSun) * sunRadiance * NdotLs;
    }

    // Sheen on transmissive fabric/velvet-coated surfaces.
    float3 sheenColor = saturate(inst.sheenParams.rgb);
    float  sheenRough = saturate(inst.sheenParams.a);
    if (any(sheenColor > 0.0f)) {
        if (inst.sheenColorTexIndex != 0xFFFFu) {
            sheenColor *= SampleMaterialTexture(inst.sheenColorTexIndex, SceneTextureUV(input.uv, input.uv1, input.instanceId, kSamplerSheenColor), input.samplerCodes, kSamplerSheenColor).rgb;
        }
        if (inst.sheenRoughnessTexIndex != 0xFFFFu) {
            sheenRough *= SampleMaterialTexture(inst.sheenRoughnessTexIndex, SceneTextureUV(input.uv, input.uv1, input.instanceId, kSamplerSheenRoughness), input.samplerCodes, kSamplerSheenRoughness).a;
        }
    }

    // Dynamic clustered punctual Point/Spot highlights (warm lamps on Bistro glass!).
    directLit += EvaluateForwardPunctualBDA(
        screenUV, viewDepth, worldPos, N, V, albedo, roughness, metallic, F0, f90Sum,
        anisotropicT, anisotropicB, aniso.z, N, roughness, 0.0f,
        sheenColor, sheenRough, diffuseScale, scene.frame, scene.lights
    );

    // Ungated SH diffuse floor for the non-transmitted fraction.
    float3 irradiance = EvaluateSH(N, scene.frame.sh) * scene.frame.ambientExposure;
    float3 diffuseIBL = albedo * (float3(1.0f) - F) * (1.0f - metallic) * diffuseScale * irradiance * occlusion;

    float3 surfRgb = diffuseIBL + specularIBL + directLit + emissive;
    if (any(sheenColor > 0.0f)) {
        float sAtten = SheenAlbedoScaling(sheenColor, sheenRough, NdotV, NdotV);
        float3 sheenR = BoxParallaxEnvDir(worldPos, reflect(-V, N), scene.frame.probeMin, scene.frame.probeMax, scene.frame.probePos);
        float3 sheenEnv = scene.prefilteredMap.SampleLevel(scene.clampSampler, sheenR, max(sheenRough, 0.2f) * 5.0f).rgb;
        surfRgb = surfRgb * sAtten + sheenEnv * scene.frame.ambientExposure * SheenEnvironmentWeight(sheenColor, NdotV) * occlusion;
        if (NdotLs > 0.0f && any(sunRadiance > 0.0f)) {
            float3 H_sun = SafeNormalize(V + L_sun, N);
            surfRgb += sheenColor * SheenCharlieBRDF(N, V, L_sun, H_sun, sheenRough) * sunRadiance * NdotLs;
        }
    }

    // Energy-conserving optical transmittance for layers behind this surface.
    // Metallic surfaces absorb transmitted energy; transmission == 0 acts opaque.
    float3 transWeight = (float3(1.0f) - F) * (1.0f - metallic) * transmission * albedo;
    bool isAdditive = (inst.flags & kInstanceFlagAdditive) != 0u;
    bool isAlphaBlend = (input.alphaMode == 2u) && !isAdditive;
    float cov = isAlphaBlend ? saturate(albedoRGBA.a) : 1.0f;

    float3 finalLayerRgb = isAdditive ? (surfRgb * albedoRGBA.a) : (surfRgb * cov);
    float3 finalLayerTrans = isAdditive ? float3(1.0f) : lerp(float3(1.0f), saturate(transWeight), cov);

    uint flags = 0u;
    if (isFrontFace) flags |= kTransNodeFlagFrontFace;
    if (transmission > 1.0e-4f) {
        flags |= kTransNodeFlagTransmissive;
    } else if (!isAlphaBlend && !isAdditive) {
        flags |= kTransNodeFlagOpaqueTrans;
    }
    if (isAlphaBlend) flags |= kTransNodeFlagAlphaBlend;
    if (isAdditive)   flags |= kTransNodeFlagAdditive;
    if (thickness <= 1.0e-5f) flags |= kTransNodeFlagThinWalled;

    ForwardFragmentTerms outTerms;
    outTerms.layerRgb         = min(max(finalLayerRgb, float3(0.0f)), float3(32768.0f));
    outTerms.layerTrans       = saturate(finalLayerTrans);
    outTerms.coverage         = cov;
    outTerms.transRoughness   = transRoughness;
    outTerms.refractOffset    = refractOffset;
    outTerms.shadingNormal    = N;
    outTerms.tint             = albedo;
    outTerms.volumeThicknessM = thickness;
    outTerms.transmission     = transmission;
    outTerms.ior              = ior;
    outTerms.roughness        = roughness;
    outTerms.metallic         = metallic;
    outTerms.nodeFlags        = flags;
    return outTerms;
}

// Lit emitters still own a compact G-buffer record. This second raster pass
// adds just their HDR radiance to LightingGI after deferred lighting, before
// screen-space reflections consume that lighting. It deliberately shares the
// alpha-mask test with PSMain/PSForward so discarded texels never contribute.
float4 PSEmissive(EmissiveGeometryOutput input) : SV_Target0 {
    MaterialSampleInputs material = MakeMaterialInputs(input.uv, input.color, input.materialIndices, input.samplerCodes,
                                                        input.baseColorFactor, input.emissiveFactor, input.pbrFactors, input.alphaMode);
    ConfigureSceneMaterial(material, input.uv1, input.instanceId);
    float4 albedo = SampleMaterialAlbedo<StandardPBRMaterial>(material);
    if (RejectMaskedAlpha(material, albedo.a)) {
        discard;
    }
    const float3 materialEmission = SampleMaterialEmissive<StandardPBRMaterial>(material);
    float3       N                = SafeNormalize(input.normal, float3(0.0f, 1.0f, 0.0f));
    // Baked irradiance is a diffuse-light transport result, not material
    // emission. This overlay restores albedo * VRAD on top of the deferred
    // pass, and it is now purely additive: PSMain wrote bakedMask = 1 for this
    // pixel, so lighting.slang has already withheld the analytic SH ambient the
    // bake itself accounts for. Nothing has to be estimated or subtracted here,
    // and the result no longer depends on ambientExposure.
    // Base alpha can instead be an envmap mask on an otherwise opaque material;
    // it controls reflection strength, not diffuse coverage. Only BLEND uses
    // base alpha as coverage. MASK pixels surviving RejectMaskedAlpha are full
    // coverage too.
    const float coverage = (material.alphaMode == 2u) ? albedo.a : 1.0f;
    const float3 bakedDiffuse = albedo.rgb * SampleBakedIrradiance(input.uv1, N, input.instanceId);
    return float4((materialEmission + bakedDiffuse) * coverage, 0.0f);
}

bool EvaluateForwardFragment(ForwardGeometryOutput input, bool isFrontFace, out ForwardFragmentTerms terms) {
    terms = (ForwardFragmentTerms) 0;
    MaterialSampleInputs material = MakeMaterialInputs(input.uv, input.color, input.materialIndices, input.samplerCodes,
                                                        input.baseColorFactor, input.emissiveFactor, input.pbrFactors, input.alphaMode);
    ConfigureSceneMaterial(material, input.uv1, input.instanceId);
    float4 albedo = SampleMaterialAlbedo<StandardPBRMaterial>(material);
    if (RejectMaskedAlpha(material, albedo.a)) {
        return false;
    }

    InstanceData inst = scene.g_instances[input.instanceId];
    bool isAdditive   = (inst.flags & kInstanceFlagAdditive) != 0u;
    bool isAlphaBlend = (material.alphaMode == 2u) && !isAdditive;

    float3 safeN = SafeNormalize(input.normal, float3(0.0f, 1.0f, 0.0f));
    if (!isFrontFace) {
        safeN = -safeN;
    }

    // Unlit materials are forward-only. Their base color and emission are both
    // self-lit terms, so include the emission here instead of the deferred
    // additive-emission pass used by ordinary lit emitters.
    if (material.isUnlit) {
        float3 emissive = SampleMaterialEmissive<StandardPBRMaterial>(material) * albedo.a;
        float cov = isAlphaBlend ? saturate(albedo.a) : 1.0f;
        terms.layerRgb      = (albedo.rgb + emissive) * (isAdditive ? albedo.a : (isAlphaBlend ? cov : 1.0f));
        terms.layerTrans    = isAdditive ? float3(1.0f) : (isAlphaBlend ? float3(1.0f - cov) : float3(0.0f));
        terms.coverage      = cov;
        terms.shadingNormal = safeN;
        terms.tint          = albedo.rgb;
        terms.ior           = 1.0f;
        terms.nodeFlags     = kTransNodeFlagUnlit | (isFrontFace ? kTransNodeFlagFrontFace : 0u) |
                              (isAlphaBlend ? kTransNodeFlagAlphaBlend : 0u) | (isAdditive ? kTransNodeFlagAdditive : 0u);
        return true;
    }

    float3 sampledEmissive = SampleMaterialEmissive<StandardPBRMaterial>(material);
    float3 emissive = sampledEmissive * albedo.a;

    if (scene.frame.fullBright != 0) {
        float cov = isAlphaBlend ? saturate(albedo.a) : 1.0f;
        terms.layerRgb      = (albedo.rgb + emissive) * (isAdditive ? albedo.a : (isAlphaBlend ? cov : 1.0f));
        terms.layerTrans    = isAdditive ? float3(1.0f) : (isAlphaBlend ? float3(1.0f - cov) : float3(0.0f));
        terms.coverage      = cov;
        terms.shadingNormal = safeN;
        terms.tint          = albedo.rgb;
        terms.ior           = 1.0f;
        terms.nodeFlags     = (isFrontFace ? kTransNodeFlagFrontFace : 0u) |
                              (isAlphaBlend ? kTransNodeFlagAlphaBlend : 0u) | (isAdditive ? kTransNodeFlagAdditive : 0u);
        return true;
    }

    float4 params = input.transmissionParams;
    float3 N = SafeNormalize(input.normal, float3(0.0f, 1.0f, 0.0f));
    if (params.x > 0.0f) {
        terms = ShadeTransmissionTerms(input, N, albedo, emissive, isFrontFace);
        return true;
    }

    // Non-transmitting two-sided surfaces flip the full tangent frame on backfaces.
    float3 T = OrthogonalTangent(N, input.tangent.xyz);
    float3 B = cross(N, T) * (input.tangent.w < 0.0f ? -1.0f : 1.0f);
    float facing = isFrontFace ? 1.0f : -1.0f;
    N *= facing;
    T *= facing;
    B *= facing;

    float2 screenUV  = input.pos.xy / max(scene.frame.screenResolution, float2(1.0f, 1.0f));
    float3 worldPos  = ReconstructWorldPos(screenUV, input.pos.z, scene.frame.invViewProj);
    float  viewDepth = max(mul(scene.frame.unjitteredViewProj, float4(worldPos, 1.0f)).w, scene.frame.nearZ);

    material.geometricNormal    = N;
    material.hasTangent         = any(input.tangent.xyz);
    material.tangentDirection   = T;
    material.bitangentDirection = B;

    SurfaceInteraction surface = ((inst.flags & kInstanceFlagClearcoat) != 0u)
                                     ? EvaluateMaterial<ClearCoatMaterial>(material, albedo, sampledEmissive)
                                     : EvaluateMaterial<StandardPBRMaterial>(material, albedo, sampledEmissive);
    float roughness = surface.roughness;
    float metallic  = surface.metallic;
    float4 aniso = SampleMaterialAnisotropy(N, T, B, SceneTextureUV(input.uv, input.uv1, input.instanceId, kSamplerAnisotropy), input.anisotropyParams, input.anisotropyTexIndex, input.samplerCodes);
    float3 anisotropicT = aniso.z > 0.0f ? UnpackAnisotropy(aniso.xy, N) : T;
    float3 anisotropicB = cross(N, anisotropicT);

    float3 Ns     = surface.normal;
    float3 Vs     = SafeNormalize(scene.frame.camPos.xyz - worldPos, Ns);
    float  NdotVs = saturate(dot(Ns, Vs));
    float3 R      = AnisotropicReflection(Ns, Vs, anisotropicB, roughness, aniso.z);
    float3 R_corr = BoxParallaxEnvDir(worldPos, R, scene.frame.probeMin, scene.frame.probeMax, scene.frame.probePos);

    // KHR_materials_specular scales dielectric F0 and grazing f90.
    float3 baseF0 = float3(kDielectricF0);
    float  f90    = 1.0f;
    if (inst.hasSpecularResponse) {
        DielectricResponse response = ResolveDielectricResponse(inst, input.uv, input.uv1, input.instanceId);
        baseF0                      = response.f0;
        f90                         = response.f90;
    }
    float3 F0      = lerp(baseF0, albedo.rgb, metallic);
    float  f90Sum  = EffectiveF90(f90, metallic);
    float3 F_rough = SpecularFresnelRoughness(NdotVs, F0, f90Sum, roughness);
    float2 envBRDF = scene.brdfLUT.SampleLevel(scene.clampSampler, float2(NdotVs, roughness), 0.0f).rg;
    float3 FssEss  = F0 * envBRDF.x + float3(f90Sum) * envBRDF.y;
    float3 prefiltered = SampleAnisotropicEnvironment(scene.prefilteredMap, scene.clampSampler, R_corr, roughness, aniso.z);
    float3 specularIBL = prefiltered * scene.frame.ambientExposure * FssEss;

    float3 irradiance = EvaluateSH(Ns, scene.frame.sh) * scene.frame.ambientExposure;
    float3 diffuseIBL = albedo.rgb * (1.0f - F_rough) * (1.0f - metallic) * irradiance;
    float3 litBase    = (diffuseIBL + specularIBL) * surface.occlusion;

    float3 coatN      = Ns;
    float  coatRough  = saturate(surface.clearcoat.z);
    float  coatFactor = saturate(surface.clearcoat.w);
    if (coatFactor > 1.0f / 255.0f) {
        coatN = UnpackNormalOctahedron(surface.clearcoat.xy * 2.0f - 1.0f);
        if (!isFrontFace && dot(coatN, N) < 0.0f) {
            coatN = -coatN;
        }
    }

    float3 sheenColor = surface.sheen.rgb;
    float  sheenRough = surface.sheen.a;

    float3 sunRadiance = scene.frame.sunRadiance.xyz;
    float3 L_sun       = SafeNormalize(scene.frame.lightDir.xyz, Ns);
    float  NdotLs      = max(dot(Ns, L_sun), 0.0f);
    if (NdotLs > 0.0f && any(sunRadiance > 0.0f)) {
        float3 H_sun   = SafeNormalize(Vs + L_sun, Ns);
        float3 F_sun   = SpecularFresnel(saturate(dot(H_sun, Vs)), F0, f90Sum);
        float3 specSun = SpecularGGX(Ns, Vs, L_sun, H_sun, roughness, F_sun, anisotropicT, anisotropicB, aniso.z);
        float3 kD_sun  = (1.0f - F_sun) * (1.0f - metallic);
        float3 sunTerm = (kD_sun * albedo.rgb / 3.14159265f + specSun) * sunRadiance * NdotLs;
        if (any(sheenColor > 0.0f)) {
            float sAtten = SheenAlbedoScaling(sheenColor, sheenRough, NdotVs, NdotLs);
            sunTerm = sunTerm * sAtten + sheenColor * SheenCharlieBRDF(Ns, Vs, L_sun, H_sun, sheenRough) * sunRadiance * NdotLs;
        }
        if (coatFactor > 1.0f / 255.0f) {
            float3 Hc    = SafeNormalize(Vs + L_sun, coatN);
            float  cNdotL = max(dot(coatN, L_sun), 0.0f);
            float  coatF = coatFactor * (0.04f + 0.96f * pow(1.0f - saturate(dot(Hc, Vs)), 5.0f));
            float3 cSpec = (cNdotL > 0.0f) ? SpecularGGX(coatN, Vs, L_sun, Hc, max(coatRough, 0.04f), float3(coatF), coatN, coatN, 0.0f) * sunRadiance * cNdotL : float3(0.0f);
            sunTerm = sunTerm * (1.0f - coatF) + cSpec;
        }
        litBase += sunTerm;
    }

    if (any(sheenColor > 0.0f)) {
        float  attenuation = SheenAlbedoScaling(sheenColor, sheenRough, NdotVs, NdotVs);
        float3 sheenR      = BoxParallaxEnvDir(worldPos, reflect(-Vs, Ns), scene.frame.probeMin, scene.frame.probeMax, scene.frame.probePos);
        float3 sheenEnv    = scene.prefilteredMap.SampleLevel(scene.clampSampler, sheenR, max(sheenRough, 0.2f) * 5.0f).rgb;
        litBase = litBase * attenuation + sheenEnv * scene.frame.ambientExposure *
                  SheenEnvironmentWeight(sheenColor, NdotVs) * surface.occlusion;
    }

    // Dynamic clustered punctual Point/Spot lights (with sheen & clearcoat!).
    litBase += EvaluateForwardPunctualBDA(
        screenUV, viewDepth, worldPos, Ns, Vs, albedo.rgb, roughness, metallic, F0, f90Sum,
        anisotropicT, anisotropicB, aniso.z, coatN, coatRough, coatFactor,
        sheenColor, sheenRough, 1.0f, scene.frame, scene.lights
    );

    if (coatFactor > 1.0f / 255.0f) {
        float  cNdotV = saturate(dot(coatN, Vs));
        float  coatF  = coatFactor * (0.04f + 0.96f * pow(1.0f - cNdotV, 5.0f));
        float3 coatR  = BoxParallaxEnvDir(worldPos, reflect(-Vs, coatN), scene.frame.probeMin, scene.frame.probeMax, scene.frame.probePos);
        float3 cEnv   = scene.prefilteredMap.SampleLevel(scene.clampSampler, coatR, max(coatRough, 0.04f) * 5.0f).rgb * scene.frame.ambientExposure;
        litBase = litBase * (1.0f - coatF) + cEnv * coatF * surface.occlusion;
    }

    float3 totalRgb = min(max(litBase + emissive, float3(0.0f)), float3(32768.0f));
    float  cov      = isAlphaBlend ? saturate(albedo.a) : 1.0f;

    terms.layerRgb      = isAdditive ? (totalRgb * albedo.a) : (isAlphaBlend ? (totalRgb * cov) : totalRgb);
    terms.layerTrans    = isAdditive ? float3(1.0f) : (isAlphaBlend ? float3(1.0f - cov) : float3(0.0f));
    terms.coverage      = cov;
    terms.shadingNormal = Ns;
    terms.tint          = albedo.rgb;
    terms.ior           = max(inst.transmissionIor, 1.0f);
    terms.roughness     = roughness;
    terms.metallic      = metallic;
    terms.nodeFlags     = (isFrontFace ? kTransNodeFlagFrontFace : 0u) |
                          (isAlphaBlend ? kTransNodeFlagAlphaBlend : 0u) |
                          (isAdditive ? kTransNodeFlagAdditive : 0u);
    return true;
}

float4 PSForward(ForwardGeometryOutput input, bool isFrontFace: SV_IsFrontFace) : SV_Target0 {
    ForwardFragmentTerms terms;
    if (!EvaluateForwardFragment(input, isFrontFace, terms)) {
        discard;
    }

    // Fallback direct-blend composition when the A-buffer is inactive (e.g. ForwardOpaque
    // draws, or a device lacking fragmentStoresAndAtomics). For transmissive draws,
    // sample the opaque snapshot with mip roughness and blend by (1 - avgTrans).
    if ((terms.nodeFlags & kTransNodeFlagTransmissive) != 0u) {
        float2 screenUV = input.pos.xy / max(scene.frame.screenResolution, float2(1.0f, 1.0f));
        float2 refractUV = saturate(screenUV + terms.refractOffset);
        float  maxLod = log2(max(scene.frame.screenResolution.x, scene.frame.screenResolution.y));
        float3 bg = scene.texTransLighting.SampleLevel(scene.clampSampler, refractUV, terms.transRoughness * maxLod).rgb;
        float3 composed = terms.layerRgb + terms.layerTrans * bg;
        float  avgTrans = dot(terms.layerTrans, float3(0.2126f, 0.7152f, 0.0722f));
        return float4(min(composed, 32768.0f), saturate(1.0f - avgTrans));
    }

    if ((terms.nodeFlags & kTransNodeFlagAdditive) != 0u) {
        return float4(terms.layerRgb, 1.0f);
    }
    if ((terms.nodeFlags & kTransNodeFlagAlphaBlend) != 0u) {
        float cov = max(terms.coverage, 1.0e-5f);
        return float4(terms.layerRgb / cov, terms.coverage);
    }
    return float4(terms.layerRgb, 1.0f);
}

// Colorless raster capture entry point for ForwardTransparentCapture: writes
// exact per-fragment records into the per-pixel linked list (A-buffer) after
// the hardware depth test against opaque depth passes. EarlyFragmentTests is
// required because the shader contains `discard` and buffer atomics: without
// it, Vulkan runs depth tests *after* the fragment shader and still executes
// PushTransparentNode() for occluded fragments behind opaque geometry.
// Safe with `discard` because ForwardTransparentCapture uses DepthWrite(false).
[earlydepthstencil]
void PSForwardCapture(ForwardGeometryOutput input, bool isFrontFace: SV_IsFrontFace) {
    ForwardFragmentTerms terms;
    if (!EvaluateForwardFragment(input, isFrontFace, terms)) {
        discard;
    }

    TransparentNode node = PackTransparentNode(
        input.pos.z,
        terms.layerRgb,
        terms.coverage,
        terms.layerTrans,
        terms.transRoughness,
        terms.refractOffset,
        terms.shadingNormal,
        terms.tint,
        terms.volumeThicknessM,
        terms.transmission,
        terms.ior,
        terms.roughness,
        terms.metallic,
        input.instanceId,
        terms.nodeFlags
    );

    PushTransparentNode(
        scene.frame.transHeadAddress,
        scene.frame.transNodeAddress,
        scene.frame.transCounterAddress,
        scene.frame.transMaxNodes,
        scene.frame.transScreenWidth,
        scene.frame.transScreenHeight,
        uint2(input.pos.xy),
        node
    );
}
