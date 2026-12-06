// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/COM/Types.hpp
//
// The vocabulary the public API speaks. Everything here is standard layout
// and trivially copyable, so it travels as plain bytes in registers, inside
// Result<T> / Option<T> return values, or via reflected ChainInNode input
// headers and never asks the two sides to agree on a container layout, an
// allocator or an exception table.
//
// The engine's own fixed-layout value types (Extent2D, BufferID, Entity, ...)
// are reused rather than mirrored. Where a struct holds growing configuration
// or creation descriptors, vtable methods accept const ChainInNode* so size
// and layout drift is caught at the boundary rather than assumed.

#include <Zahlen/Asset/AssetID.hpp>
#include <Zahlen/Render/RenderIDs.hpp>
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
#include <span>
#include <type_traits>

namespace ZHLN::COM {

// --- Chainable material descriptors and the raw mesh stream upload -----------

enum class AlphaMode : uint8_t {
    Opaque   = 0,
    Mask     = 1,
    Blend    = 2,
    Additive = 3,
};

struct MaterialConfig {
    ZHLN::FVec4 baseColor         {1.0f, 1.0f, 1.0f, 1.0f};
    ZHLN::FVec3 emissive          {0.0f, 0.0f, 0.0f};
    float       metallic          = 0.0f;
    float       roughness         = 0.5f;
    float       normalScale       = 1.0f;
    float       occlusionStrength = 1.0f;
    float       alphaCutoff       = 0.5f;
    TextureID   albedoMap {};
    TextureID   normalMap {};
    TextureID   pbrMap {};
    TextureID   emissiveMap {};
    TextureID   occlusionMap {};
    AlphaMode   alphaMode         = AlphaMode::Opaque;
    bool        doubleSided       = false;
    bool        unlit             = false;

    [[nodiscard]] static constexpr auto Basic(
        ZHLN::FVec4 color = {1.0f, 1.0f, 1.0f, 1.0f}, float roughness = 0.5f, float metallic = 0.0f, bool twoSided = false
    ) noexcept -> MaterialConfig {
        return {.baseColor = color, .metallic = metallic, .roughness = roughness, .doubleSided = twoSided};
    }

    [[nodiscard]] static constexpr auto Transparent(
        ZHLN::FVec4 color = {1.0f, 1.0f, 1.0f, 1.0f}, float roughness = 0.1f, bool twoSided = false
    ) noexcept -> MaterialConfig {
        return {.baseColor = color, .metallic = 0.0f, .roughness = roughness, .alphaMode = AlphaMode::Blend, .doubleSided = twoSided};
    }

    [[nodiscard]] static constexpr auto Unlit(ZHLN::FVec4 color = {1.0f, 1.0f, 1.0f, 1.0f}) noexcept -> MaterialConfig {
        return {.baseColor = color, .metallic = 0.0f, .roughness = 1.0f, .unlit = true};
    }
};

// Orthogonal material extension slices chained alongside MaterialConfig in
// IGraphicsDevice::CreateMaterial / RegisterMaterial / GetMaterial.
namespace Material {

struct Clearcoat {
    TextureID clearcoatMap {};
    TextureID clearcoatRoughnessMap {};
    TextureID clearcoatNormalMap {};
    float     clearcoatFactor          = 0.0f;
    float     clearcoatRoughnessFactor = 0.0f;
    float     clearcoatNormalScale     = 1.0f;
};

struct Transmission {
    TextureID transmissionMap {};
    TextureID volumeThicknessMap {};
    float     transmissionFactor = 0.0f;
    float     volumeThicknessM   = 0.0f;
    float     ior                = 1.5f;
};

struct Iridescence {
    TextureID iridescenceMap {};
    TextureID filmThicknessMap {};
    float     iridescenceFactor  = 0.0f;
    float     filmThicknessNm    = 0.0f;
    float     filmThicknessMinNm = 0.0f;
};

struct Sheen {
    TextureID   sheenColorMap {};
    TextureID   sheenRoughnessMap {};
    ZHLN::FVec3 sheenColorFactor     {0.0f, 0.0f, 0.0f};
    float       sheenRoughnessFactor = 0.0f;
};

struct Anisotropy {
    TextureID anisotropyMap {};
    float     anisotropyStrength = 0.0f;
    float     anisotropyRotation = 0.0f;
};

struct Specular {
    TextureID   specularMap {};
    ZHLN::FVec3 specularColorFactor {1.0f, 1.0f, 1.0f};
    float       specularFactor      = 1.0f;
    uint32_t    specularTexMode     = 0;
    bool        specularEnabled     = true;
};

struct BakedLighting {
    TextureID bakedIrradianceMap {};
    float     bakedIrradianceScale = 1.0f;
};

struct EnvironmentReflection {
    float environmentReflectionFactor    = 1.0f;
    bool  environmentReflectionEnabled   = true;
    bool  environmentReflectionAlphaMask = false;
};

} // namespace Material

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
    std::same_as<std::remove_cvref_t<T>, Material::Clearcoat> ||
    std::same_as<std::remove_cvref_t<T>, Material::Transmission> ||
    std::same_as<std::remove_cvref_t<T>, Material::Iridescence> ||
    std::same_as<std::remove_cvref_t<T>, Material::Sheen> ||
    std::same_as<std::remove_cvref_t<T>, Material::Anisotropy> ||
    std::same_as<std::remove_cvref_t<T>, Material::Specular> ||
    std::same_as<std::remove_cvref_t<T>, Material::BakedLighting> ||
    std::same_as<std::remove_cvref_t<T>, Material::EnvironmentReflection>;

template <typename T>
concept MaterialDescriptorSlice =
    MaterialQuerySlice<T> ||
    std::same_as<std::remove_cvref_t<T>, MaterialSamplerOverrides> ||
    std::same_as<std::remove_cvref_t<T>, MaterialTransformOverrides>;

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
static_assert(std::is_standard_layout_v<VertexPosition> && std::is_trivially_copyable_v<VertexPosition>);
static_assert(std::is_standard_layout_v<VertexTangentFrame> && std::is_trivially_copyable_v<VertexTangentFrame>);
static_assert(std::is_standard_layout_v<VertexSurface> && std::is_trivially_copyable_v<VertexSurface>);
static_assert(std::is_standard_layout_v<VertexSkin> && std::is_trivially_copyable_v<VertexSkin>);

static_assert(std::is_standard_layout_v<MaterialConfig> && std::is_trivially_copyable_v<MaterialConfig>);
static_assert(sizeof(MaterialConfig) == 96);
static_assert(std::is_standard_layout_v<Material::Clearcoat> && std::is_trivially_copyable_v<Material::Clearcoat>);
static_assert(std::is_standard_layout_v<Material::Transmission> && std::is_trivially_copyable_v<Material::Transmission>);
static_assert(std::is_standard_layout_v<Material::Iridescence> && std::is_trivially_copyable_v<Material::Iridescence>);
static_assert(std::is_standard_layout_v<Material::Sheen> && std::is_trivially_copyable_v<Material::Sheen>);
static_assert(std::is_standard_layout_v<Material::Anisotropy> && std::is_trivially_copyable_v<Material::Anisotropy>);
static_assert(std::is_standard_layout_v<Material::Specular> && std::is_trivially_copyable_v<Material::Specular>);
static_assert(std::is_standard_layout_v<Material::BakedLighting> && std::is_trivially_copyable_v<Material::BakedLighting>);
static_assert(std::is_standard_layout_v<Material::EnvironmentReflection> && std::is_trivially_copyable_v<Material::EnvironmentReflection>);
static_assert(std::is_standard_layout_v<MaterialSlotSampler> && std::is_trivially_copyable_v<MaterialSlotSampler>);
static_assert(std::is_standard_layout_v<MaterialSlotTransform> && std::is_trivially_copyable_v<MaterialSlotTransform>);
static_assert(std::is_standard_layout_v<MaterialSamplerOverrides> && std::is_trivially_copyable_v<MaterialSamplerOverrides>);
static_assert(std::is_standard_layout_v<MaterialTransformOverrides> && std::is_trivially_copyable_v<MaterialTransformOverrides>);

} // namespace ZHLN::COM
