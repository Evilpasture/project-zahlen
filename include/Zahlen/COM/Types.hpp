// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/COM/Types.hpp
//
// The vocabulary the public API speaks. Everything here is standard layout
// and trivially copyable, so it travels as plain bytes in registers or via
// reflected ChainInNode / ChainOutNode headers and never asks the two sides to
// agree on a container layout, an allocator or an exception table.
//
// The engine's own fixed-layout value types (Extent2D, BufferID, Entity, ...)
// are reused rather than mirrored. Where a struct holds growing configuration
// or asset state, vtable methods accept ChainInNode* / ChainOutNode* so size
// and layout drift is caught at the boundary rather than assumed.

#include <Zahlen/Core/AssetID.hpp>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Core/COM/Types.hpp>
#include <Zahlen/ECS/Entity.hpp>
#include <Zahlen/Math/Geometry2D.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/Math/Vec4.hpp>
#include <Zahlen/Render/GraphicsSettings.hpp>
#include <Zahlen/Render/RenderIDs.hpp>
#include <Zahlen/Render/Types.hpp>
#include <Zahlen/Render/Vertex.hpp>

#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace ZHLN::COM {

// --- Chainable GPU resource & procedural geometry descriptors ----------------

struct BufferCreateInfo {
    BufferUsage           usage  = BufferUsage::Storage;
    Span<const std::byte> data   = {};
    size_t                size   = 0;
    uint32_t              stride = 1;
};

struct TextureCreateInfo {
    // Empty name requests an independently owned anonymous RGBA8 texture.
    StringView            name         = {};
    Span<const std::byte> pixels       = {};
    Extent2D              extent       = {};
    bool                  isSRGB       = true;
    bool                  generateMips = true;
    bool                  isHDR        = false;
};

struct MaterialConfig {
    ZHLN::FVec4 baseColor         {1.0f, 1.0f, 1.0f, 1.0f};
    ZHLN::FVec3 emissive          {0.0f, 0.0f, 0.0f};
    float       metallic          = 0.0f;
    float       roughness         = 0.5f;
    float       normalScale       = 1.0f;
    float       occlusionStrength = 1.0f;
    float       alphaCutoff       = 0.5f;
    TextureID   albedoMap         = TextureID::Invalid;
    TextureID   normalMap         = TextureID::Invalid;
    TextureID   pbrMap            = TextureID::Invalid;
    TextureID   emissiveMap       = TextureID::Invalid;
    TextureID   occlusionMap      = TextureID::Invalid;
    uint32_t    alphaMode         = 0;
    bool        doubleSided       = false;
    bool        unlit             = false;
    bool        alphaBlend        = false;
    bool        additiveBlend     = false;

    [[nodiscard]] static constexpr auto Basic(
        ZHLN::FVec4 color = {1.0f, 1.0f, 1.0f, 1.0f}, float roughness = 0.5f, float metallic = 0.0f, bool twoSided = false
    ) noexcept -> MaterialConfig {
        return {.baseColor = color, .metallic = metallic, .roughness = roughness, .doubleSided = twoSided};
    }

    [[nodiscard]] static constexpr auto Transparent(
        ZHLN::FVec4 color = {1.0f, 1.0f, 1.0f, 1.0f}, float roughness = 0.1f, bool twoSided = false
    ) noexcept -> MaterialConfig {
        return {.baseColor = color, .metallic = 0.0f, .roughness = roughness, .alphaMode = 2, .doubleSided = twoSided, .alphaBlend = true};
    }

    [[nodiscard]] static constexpr auto Unlit(ZHLN::FVec4 color = {1.0f, 1.0f, 1.0f, 1.0f}) noexcept -> MaterialConfig {
        return {.baseColor = color, .metallic = 0.0f, .roughness = 1.0f, .unlit = true};
    }
};

// Orthogonal material extension slices chained alongside MaterialConfig in
// IGraphicsDevice::CreateMaterial / RegisterMaterial / GetMaterial.
struct MaterialClearcoatDesc {
    TextureID clearcoatMap             = TextureID::Invalid;
    TextureID clearcoatRoughnessMap    = TextureID::Invalid;
    TextureID clearcoatNormalMap       = TextureID::Invalid;
    float     clearcoatFactor          = 0.0f;
    float     clearcoatRoughnessFactor = 0.0f;
    float     clearcoatNormalScale     = 1.0f;
};

struct MaterialTransmissionDesc {
    TextureID transmissionMap    = TextureID::Invalid;
    TextureID volumeThicknessMap = TextureID::Invalid;
    float     transmissionFactor = 0.0f;
    float     volumeThicknessM   = 0.0f;
    float     ior                = 1.5f;
};

struct MaterialIridescenceDesc {
    TextureID iridescenceMap     = TextureID::Invalid;
    TextureID filmThicknessMap   = TextureID::Invalid;
    float     iridescenceFactor  = 0.0f;
    float     filmThicknessNm    = 0.0f;
    float     filmThicknessMinNm = 0.0f;
};

struct MaterialSheenDesc {
    TextureID   sheenColorMap        = TextureID::Invalid;
    TextureID   sheenRoughnessMap    = TextureID::Invalid;
    ZHLN::FVec3 sheenColorFactor     {0.0f, 0.0f, 0.0f};
    float       sheenRoughnessFactor = 0.0f;
};

struct MaterialAnisotropyDesc {
    TextureID anisotropyMap      = TextureID::Invalid;
    float     anisotropyStrength = 0.0f;
    float     anisotropyRotation = 0.0f;
};

struct MaterialSpecularDesc {
    TextureID   specularMap         = TextureID::Invalid;
    ZHLN::FVec3 specularColorFactor {1.0f, 1.0f, 1.0f};
    float       specularFactor      = 1.0f;
    uint32_t    specularTexMode     = 0;
    bool        specularEnabled     = true;
};

struct MaterialBakedLightingDesc {
    TextureID bakedIrradianceMap   = TextureID::Invalid;
    float     bakedIrradianceScale = 1.0f;
};

struct MaterialEnvironmentReflectionDesc {
    float environmentReflectionFactor    = 1.0f;
    bool  environmentReflectionEnabled   = true;
    bool  environmentReflectionAlphaMask = false;
};

struct MaterialSlotSampler {
    MaterialTextureSlot   slot    = MaterialTextureSlot::Albedo;
    TextureSamplerAddress address {};
};

struct MaterialSlotTransform {
    MaterialTextureSlot      slot      = MaterialTextureSlot::Albedo;
    MaterialTextureTransform transform {};
};

struct MaterialSamplerOverrides {
    Span<const MaterialSlotSampler> samplers {};
};

struct MaterialTransformOverrides {
    Span<const MaterialSlotTransform> transforms {};
};

template <typename T>
concept MaterialQuerySlice =
    std::same_as<std::remove_cvref_t<T>, MaterialConfig> ||
    std::same_as<std::remove_cvref_t<T>, MaterialClearcoatDesc> ||
    std::same_as<std::remove_cvref_t<T>, MaterialTransmissionDesc> ||
    std::same_as<std::remove_cvref_t<T>, MaterialIridescenceDesc> ||
    std::same_as<std::remove_cvref_t<T>, MaterialSheenDesc> ||
    std::same_as<std::remove_cvref_t<T>, MaterialAnisotropyDesc> ||
    std::same_as<std::remove_cvref_t<T>, MaterialSpecularDesc> ||
    std::same_as<std::remove_cvref_t<T>, MaterialBakedLightingDesc> ||
    std::same_as<std::remove_cvref_t<T>, MaterialEnvironmentReflectionDesc>;

template <typename T>
concept MaterialDescriptorSlice =
    MaterialQuerySlice<T> ||
    std::same_as<std::remove_cvref_t<T>, MaterialSamplerOverrides> ||
    std::same_as<std::remove_cvref_t<T>, MaterialTransformOverrides>;

struct MeshBuildOptions {
    bool buildBLAS = false;
};

// Raw vertex/index stream upload descriptor. Populate either `indices16` or
// `indices32` for indexed meshes; `positions` is required.
struct MeshStreamsDesc {
    Span<const VertexPosition>     positions     = {};
    Span<const VertexTangentFrame> tangentFrames = {};
    Span<const VertexSurface>      surfaces      = {};
    Span<const VertexSkin>         skin          = {};
    Span<const uint16_t>           indices16     = {};
    Span<const uint32_t>           indices32     = {};
};

struct BoxMeshDesc {
    ZHLN::FVec3 halfExtents {0.5f, 0.5f, 0.5f};
    ZHLN::FVec4 color       {0.8f, 0.4f, 0.2f, 1.0f};
};

struct PlaneMeshDesc {
    float       extent = 10.0f;
    ZHLN::FVec4 color  {0.6f, 0.6f, 0.6f, 1.0f};
};

struct SphereMeshDesc {
    float       radius = 0.5f;
    ZHLN::FVec4 color  {0.8f, 0.4f, 0.2f, 1.0f};
};

struct CylinderMeshDesc {
    float       radius = 0.5f;
    float       height = 1.0f;
    ZHLN::FVec4 color  {0.8f, 0.4f, 0.2f, 1.0f};
};

struct ConeMeshDesc {
    float       radius = 0.5f;
    float       height = 1.0f;
    ZHLN::FVec4 color  {0.8f, 0.4f, 0.2f, 1.0f};
};

struct TetrahedronMeshDesc {
    uint8_t reserved = 0;
};

// The engine vocabulary this boundary hands across, checked rather than
// assumed. A type that stops satisfying these rules breaks the boundary, and it
// should say so here and not in a consumer's crash report.
static_assert(std::is_standard_layout_v<Extent2D> && std::is_trivially_copyable_v<Extent2D>);
static_assert(std::is_standard_layout_v<ViewportRect> && std::is_trivially_copyable_v<ViewportRect>);
static_assert(std::is_standard_layout_v<Entity> && std::is_trivially_copyable_v<Entity>);
static_assert(std::is_standard_layout_v<BufferID> && std::is_trivially_copyable_v<BufferID>);
static_assert(std::is_standard_layout_v<TextureID> && std::is_trivially_copyable_v<TextureID>);
static_assert(std::is_standard_layout_v<MaterialID> && std::is_trivially_copyable_v<MaterialID>);
static_assert(std::is_standard_layout_v<BufferUsage> && std::is_trivially_copyable_v<BufferUsage>);
static_assert(std::is_standard_layout_v<Mesh> && std::is_trivially_copyable_v<Mesh>);
static_assert(std::is_standard_layout_v<VertexPosition> && std::is_trivially_copyable_v<VertexPosition>);
static_assert(std::is_standard_layout_v<VertexTangentFrame> && std::is_trivially_copyable_v<VertexTangentFrame>);
static_assert(std::is_standard_layout_v<VertexSurface> && std::is_trivially_copyable_v<VertexSurface>);
static_assert(std::is_standard_layout_v<VertexSkin> && std::is_trivially_copyable_v<VertexSkin>);

static_assert(std::is_standard_layout_v<BufferCreateInfo> && std::is_trivially_copyable_v<BufferCreateInfo>);
static_assert(std::is_standard_layout_v<TextureCreateInfo> && std::is_trivially_copyable_v<TextureCreateInfo>);
static_assert(std::is_standard_layout_v<MaterialConfig> && std::is_trivially_copyable_v<MaterialConfig>);
static_assert(sizeof(MaterialConfig) == 96);
static_assert(std::is_standard_layout_v<MaterialClearcoatDesc> && std::is_trivially_copyable_v<MaterialClearcoatDesc>);
static_assert(std::is_standard_layout_v<MaterialTransmissionDesc> && std::is_trivially_copyable_v<MaterialTransmissionDesc>);
static_assert(std::is_standard_layout_v<MaterialIridescenceDesc> && std::is_trivially_copyable_v<MaterialIridescenceDesc>);
static_assert(std::is_standard_layout_v<MaterialSheenDesc> && std::is_trivially_copyable_v<MaterialSheenDesc>);
static_assert(std::is_standard_layout_v<MaterialAnisotropyDesc> && std::is_trivially_copyable_v<MaterialAnisotropyDesc>);
static_assert(std::is_standard_layout_v<MaterialSpecularDesc> && std::is_trivially_copyable_v<MaterialSpecularDesc>);
static_assert(std::is_standard_layout_v<MaterialBakedLightingDesc> && std::is_trivially_copyable_v<MaterialBakedLightingDesc>);
static_assert(std::is_standard_layout_v<MaterialEnvironmentReflectionDesc> && std::is_trivially_copyable_v<MaterialEnvironmentReflectionDesc>);
static_assert(std::is_standard_layout_v<MaterialSlotSampler> && std::is_trivially_copyable_v<MaterialSlotSampler>);
static_assert(std::is_standard_layout_v<MaterialSlotTransform> && std::is_trivially_copyable_v<MaterialSlotTransform>);
static_assert(std::is_standard_layout_v<MaterialSamplerOverrides> && std::is_trivially_copyable_v<MaterialSamplerOverrides>);
static_assert(std::is_standard_layout_v<MaterialTransformOverrides> && std::is_trivially_copyable_v<MaterialTransformOverrides>);
static_assert(std::is_standard_layout_v<MeshBuildOptions> && std::is_trivially_copyable_v<MeshBuildOptions>);
static_assert(std::is_standard_layout_v<MeshStreamsDesc> && std::is_trivially_copyable_v<MeshStreamsDesc>);
static_assert(std::is_standard_layout_v<BoxMeshDesc> && std::is_trivially_copyable_v<BoxMeshDesc>);
static_assert(std::is_standard_layout_v<PlaneMeshDesc> && std::is_trivially_copyable_v<PlaneMeshDesc>);
static_assert(std::is_standard_layout_v<SphereMeshDesc> && std::is_trivially_copyable_v<SphereMeshDesc>);
static_assert(std::is_standard_layout_v<CylinderMeshDesc> && std::is_trivially_copyable_v<CylinderMeshDesc>);
static_assert(std::is_standard_layout_v<ConeMeshDesc> && std::is_trivially_copyable_v<ConeMeshDesc>);
static_assert(std::is_standard_layout_v<TetrahedronMeshDesc> && std::is_trivially_copyable_v<TetrahedronMeshDesc>);

// Pipeline configuration crosses via ChainInNode / ChainOutNode, either as a
// whole GraphicsSettings or as individual sub-slices.
static_assert(std::is_standard_layout_v<GraphicsSettings> && std::is_trivially_copyable_v<GraphicsSettings>);
static_assert(std::is_standard_layout_v<GISettings> && std::is_trivially_copyable_v<GISettings>);
static_assert(std::is_standard_layout_v<ShadowSettings> && std::is_trivially_copyable_v<ShadowSettings>);
static_assert(std::is_standard_layout_v<RayTracingConfig> && std::is_trivially_copyable_v<RayTracingConfig>);
static_assert(std::is_standard_layout_v<EnvironmentSettings> && std::is_trivially_copyable_v<EnvironmentSettings>);
static_assert(std::is_standard_layout_v<AAState> && std::is_trivially_copyable_v<AAState>);

} // namespace ZHLN::COM
