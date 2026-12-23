// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Renderer- and engine-internal GPU material representation and build input.
// External callers interact with materials exclusively via ZHLN::MaterialID and
// orthogonal COM descriptor slices on COM::IGraphicsDevice.

#include <Zahlen/Core/Array.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include <Zahlen/Math/Vec2.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/Math/Vec4.hpp>
#include <Zahlen/Render/IDs.hpp>
#include <Zahlen/Render/Types.hpp>
#include <Render/Mesh.hpp>
#include <array>
#include <cstdint>

namespace ZHLN::Renderer {

using MaterialSamplerAddresses  = std::array<TextureSamplerAddress, kMaterialTextureSlotCount>;
using MaterialTextureTransforms = std::array<MaterialTextureTransform, kMaterialTextureSlotCount>;

struct Material {
    PipelineID pipeline        {};
    PipelineID prePassPipeline {};
    TextureID  albedoMap       {};
    TextureID  normalMap       {};
    TextureID  pbrMap          {};
    TextureID  emissiveMap     {};
    // Authoritative static diffuse irradiance (for example Source VRAD), not
    // AO and not material emission. It is sampled with the mesh's UV1.
    TextureID   bakedIrradianceMap   {};
    float       bakedIrradianceScale = 1.0f;
    ZHLN::FVec4 baseColorFactor      = {1.0f, 1.0f, 1.0f, 1.0f};
    ZHLN::FVec4 emissiveFactor       = {0.0f, 0.0f, 0.0f, 1.0f};
    float       metallicFactor       = 1.0f;
    float       roughnessFactor      = 1.0f;
    float       alphaCutoff          = 0.5f;
    uint32_t    alphaMode            = 0;
    bool        doubleSided          = false;
    bool        unlit                = false; // KHR_materials_unlit: base color without lighting.
    bool        additiveBlend        = false;
    float       transmissionFactor   = 0.0f;
    TextureID   transmissionMap      {};
    float       iridescenceFactor    = 0.0f;
    float       filmThicknessNm      = 0.0f;
    float       filmThicknessMinNm   = 0.0f;
    float       volumeThicknessM     = 0.0f;
    float       ior                  = 1.5f;
    float       normalScale          = 1.0f;
    TextureID   filmThicknessMap     {};
    TextureID   iridescenceMap       {};
    TextureID   volumeThicknessMap   {};
    float       clearcoatFactor          = 0.0f;
    float       clearcoatRoughnessFactor = 0.0f;
    float       clearcoatNormalScale     = 1.0f;
    TextureID   clearcoatMap             {};
    TextureID   clearcoatRoughnessMap    {};
    TextureID   clearcoatNormalMap       {};
    float       anisotropyStrength       = 0.0f;
    float       anisotropyRotation       = 0.0f; // Radians about the surface normal, from the tangent.
    TextureID   anisotropyMap            {};
    ZHLN::FVec3 sheenColorFactor {0.0f, 0.0f, 0.0f};
    float       sheenRoughnessFactor = 0.0f;
    TextureID   sheenColorMap        {};
    TextureID   sheenRoughnessMap    {};
    TextureID   occlusionMap         {};
    float       occlusionStrength    = 1.0f;
    // KHR_materials_specular. Absent, the extension's defaults reproduce the
    // engine's own 0.04 dielectric reflectance exactly, so `specularEnabled`
    // (the extension being declared on this material) is what decides whether
    // the authored response replaces that baseline.
    bool        specularEnabled = false;
    bool        environmentReflectionEnabled   = false;
    bool        environmentReflectionAlphaMask = false;
    float       environmentReflectionFactor    = 1.0f;
    float       specularFactor                 = 1.0f;
    ZHLN::FVec3 specularColorFactor {1.0f, 1.0f, 1.0f};
    TextureID   specularMap {};
    // 0 = specularColorTexture.rgb + specularTexture.a shared image,
    // 1 = specularTexture.a only, 2 = specularColorTexture.rgb only.
    uint32_t                  specularTexMode = 0;
    MaterialSamplerAddresses  textureSamplers {};
    MaterialTextureTransforms textureTransforms {};

    template <typename Fn>
    constexpr void ForEachTexture(Fn&& fn) const noexcept {
        fn(albedoMap);
        fn(normalMap);
        fn(pbrMap);
        fn(emissiveMap);
        fn(bakedIrradianceMap);
        fn(transmissionMap);
        fn(filmThicknessMap);
        fn(iridescenceMap);
        fn(volumeThicknessMap);
        fn(clearcoatMap);
        fn(clearcoatRoughnessMap);
        fn(clearcoatNormalMap);
        fn(anisotropyMap);
        fn(sheenColorMap);
        fn(sheenRoughnessMap);
        fn(occlusionMap);
        fn(specularMap);
    }
};

struct MaterialBuildDesc {
    bool doubleSided   = false;
    bool unlit         = false;
    bool alphaBlend    = false;
    bool additiveBlend = false;

    uint32_t    alphaMode          = 0;
    float       alphaCutoff        = 0.5f;
    float       metallic           = 0.0f;
    float       roughness          = 0.5f;
    ZHLN::FVec4 baseColor          = {1.0f, 1.0f, 1.0f, 1.0f};
    ZHLN::FVec4 emissive           = {0.0f, 0.0f, 0.0f, 1.0f};
    float       transmissionFactor = 0.0f;
    TextureID   transmissionMap    {};
    float       iridescenceFactor  = 0.0f;
    float       filmThicknessNm    = 0.0f;
    float       filmThicknessMinNm = 0.0f;
    float       volumeThicknessM   = 0.0f;
    float       ior                = 1.5f;
    float       normalScale        = 1.0f;

    TextureID albedoMap   {};
    TextureID normalMap   {};
    TextureID pbrMap      {};
    TextureID emissiveMap {};
    TextureID bakedIrradianceMap       {};
    float     bakedIrradianceScale     = 1.0f;
    TextureID filmThicknessMap         {};
    TextureID iridescenceMap           {};
    TextureID volumeThicknessMap       {};
    float     clearcoatFactor          = 0.0f;
    float     clearcoatRoughnessFactor = 0.0f;
    float     clearcoatNormalScale     = 1.0f;
    TextureID clearcoatMap             {};
    TextureID clearcoatRoughnessMap    {};
    TextureID clearcoatNormalMap       {};
    float     anisotropyStrength       = 0.0f;
    float     anisotropyRotation       = 0.0f;
    TextureID anisotropyMap            {};
    ZHLN::FVec3 sheenColorFactor {0.0f, 0.0f, 0.0f};
    float       sheenRoughnessFactor = 0.0f;
    TextureID   sheenColorMap        {};
    TextureID   sheenRoughnessMap    {};
    TextureID   occlusionMap         {};
    float       occlusionStrength    = 1.0f;
    bool        specularEnabled      = false;
    bool        environmentReflectionEnabled   = false;
    bool        environmentReflectionAlphaMask = false;
    float       environmentReflectionFactor    = 1.0f;
    float       specularFactor                 = 1.0f;
    ZHLN::FVec3 specularColorFactor {1.0f, 1.0f, 1.0f};
    TextureID   specularMap     {};
    uint32_t    specularTexMode = 0;
    MaterialSamplerAddresses  textureSamplers {};
    MaterialTextureTransforms textureTransforms {};

    [[nodiscard]] static constexpr auto Basic(
        ZHLN::FVec4 color = {1.0f, 1.0f, 1.0f, 1.0f}, float roughness = 0.5f, float metallic = 0.0f, bool twoSided = false
    ) noexcept -> MaterialBuildDesc {
        return MaterialBuildDesc {.doubleSided = twoSided, .metallic = metallic, .roughness = roughness, .baseColor = color};
    }

    [[nodiscard]] static constexpr auto Transparent(
        ZHLN::FVec4 color = {1.0f, 1.0f, 1.0f, 1.0f}, float roughness = 0.1f, bool twoSided = false
    ) noexcept -> MaterialBuildDesc {
        return MaterialBuildDesc {
            .doubleSided = twoSided, .alphaBlend = true, .alphaMode = 2, .metallic = 0.0f, .roughness = roughness, .baseColor = color
        };
    }

    [[nodiscard]] static constexpr auto Unlit(ZHLN::FVec4 color = {1.0f, 1.0f, 1.0f, 1.0f}) noexcept -> MaterialBuildDesc {
        return MaterialBuildDesc {.unlit = true, .metallic = 0.0f, .roughness = 1.0f, .baseColor = color};
    }
};

struct CSGCutterParams {
    Mesh         mesh;
    Material     material;
    ZHLN::Mat4x4 transform           = ZHLN::Mat4x4::Identity();
    ZHLN::Mat4x4 prevTransform       = ZHLN::Mat4x4::Identity();
    float        cullRadius          = 1.0f;
    CSGOperation operation           = CSGOperation::Difference;
    uint32_t     jointOffset         = 0;
    BufferID     skinnedVertexBuffer {};
    DrawFlags    flags               = DrawFlags::None;
};

struct CSGDrawParams {
    DrawParams                   eyeParams;
    ZHLN::Array<CSGCutterParams> cutters;
};

} // namespace ZHLN::Renderer
