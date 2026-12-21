// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <Zahlen/Core/EnumFlags.hpp>
#include <Zahlen/Core/Reflection/Enums.hpp>
#include <Zahlen/Math/Vec2.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/Math/Vec4.hpp>
#include <Zahlen/Core/FixedArray.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include <Zahlen/Render/IDs.hpp>
#include <Zahlen/Render/Vertex.hpp>
#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <type_traits>

namespace ZHLN {

// What a scene light *is*. Sized and ordered by the C++ ABI alone: the shader has
// its own enum, emitted from uniforms.slang, and src/Render/GPUPack.cpp maps one to
// the other. Nothing here may be reordered to match a shader.
enum class LightType : uint8_t {
    Directional = 0,
    Point,
    Spot,
    Area,
    Sun,
};
static_assert(sizeof(LightType) == 1, "a light's classification is one byte of scene data, not a uniform word");

// Public buffer role. GeometryManager maps this to Vk::BufferUsage bits.
enum class BufferUsage : uint8_t {
    Vertex,
    Index,
    Storage,
    Uniform,
    SkinScratch, // skinned-mesh deform target: pos + tangent frame, no host upload
};

template <typename T>
concept ValidIndexType = std::same_as<std::remove_cv_t<T>, uint16_t> || std::same_as<std::remove_cv_t<T>, uint32_t>;

namespace Render {

struct Buffer {
    BufferUsage                usage  = BufferUsage::Storage;
    std::span<const std::byte> data   = {}; // empty = zero-fill / uninitialized
    size_t                     size   = 0;  // used when data is empty
    uint32_t                   stride = 1;  // bytes per element
};

} // namespace Render

// glTF sampler wrapping is attached to a texture *reference*, not its image:
// multiple texture objects may share the same image with different S/T modes.
enum class TextureWrap : uint8_t { Repeat = 0, ClampToEdge = 1, MirroredRepeat = 2 };
struct TextureSamplerAddress {
    TextureWrap    s                                                       = TextureWrap::Repeat;
    TextureWrap    t                                                       = TextureWrap::Repeat;
    constexpr bool operator==(const TextureSamplerAddress&) const noexcept = default;
};

// Public 2D / render-texture pixel formats and mipmap generation policy shared
// across both the internal RenderContext and the public IGraphicsDevice /
// ITextureCache boundaries.
enum class TextureFormat : uint8_t {
    RGBA8_SRGB  = 0,
    RGBA8_UNorm = 1,
    RGBA16F     = 2,
    RGBA32F     = 3,
};

enum class MipMode : uint8_t {
    Generate = 0,
    Single   = 1,
};

[[nodiscard]] constexpr auto BytesPerPixel(TextureFormat format) noexcept -> size_t {
    switch (format) {
        case TextureFormat::RGBA8_SRGB:
        case TextureFormat::RGBA8_UNorm:
            return 4u;
        case TextureFormat::RGBA16F:
            return 8u;
        case TextureFormat::RGBA32F:
            return 16u;
    }
    return 0u;
}

template <typename Elem>
concept TexturePixelElement =
    std::same_as<std::remove_cv_t<Elem>, std::byte>   ||
    std::same_as<std::remove_cv_t<Elem>, uint8_t>     ||
    std::same_as<std::remove_cv_t<Elem>, uint16_t>    ||
    std::same_as<std::remove_cv_t<Elem>, uint32_t>    ||
    std::same_as<std::remove_cv_t<Elem>, PackedRGBA8> ||
    std::same_as<std::remove_cv_t<Elem>, float>       ||
    std::same_as<std::remove_cv_t<Elem>, FVec4>;

template <TexturePixelElement Elem>
[[nodiscard]] consteval auto DefaultTextureFormat() noexcept -> TextureFormat {
    using E = std::remove_cv_t<Elem>;
    if constexpr (std::same_as<E, float> || std::same_as<E, FVec4>) return TextureFormat::RGBA32F;
    if constexpr (std::same_as<E, uint16_t>)                        return TextureFormat::RGBA16F;
    return TextureFormat::RGBA8_SRGB;
}

template <TexturePixelElement Elem>
[[nodiscard]] constexpr auto TextureElementMatchesFormat(TextureFormat format) noexcept -> bool {
    using E = std::remove_cv_t<Elem>;
    if constexpr (std::same_as<E, std::byte>) {
        return BytesPerPixel(format) != 0u;
    } else if constexpr (std::same_as<E, uint8_t> || std::same_as<E, uint32_t> || std::same_as<E, PackedRGBA8>) {
        return format == TextureFormat::RGBA8_SRGB || format == TextureFormat::RGBA8_UNorm;
    } else if constexpr (std::same_as<E, uint16_t>) {
        return format == TextureFormat::RGBA16F;
    } else {
        return format == TextureFormat::RGBA32F;
    }
}

// Each material texture reference can choose its own S/T wrap modes.
enum class MaterialTextureSlot : uint8_t {
    Albedo,
    Normal,
    Pbr,
    Emissive,
    Clearcoat,
    ClearcoatRoughness,
    ClearcoatNormal,
    Anisotropy,
    Iridescence,
    FilmThickness,
    VolumeThickness,
    SheenColor,
    SheenRoughness,
    Occlusion,
    Transmission,
    Specular
};
// The slot count is reflected, not sentineled: a Count enumerator would make
// every reflection tool (EnumCount, EnumNames, ForEachEnumerator, EnumToString)
// see a phantom seventeenth slot.
inline constexpr size_t   kMaterialTextureSlotCount    = Reflect::EnumCount<MaterialTextureSlot>();
inline constexpr uint32_t kMaterialSamplerVariantCount = 9; // Three S modes x three T modes.

// glTF textureInfo, not the image, owns the UV transform and set selection.
// Apply offset + rotation * scale to TEXCOORD_0 or TEXCOORD_1 per reference.
//
// The two 2-component fields are ZHLN::FVec2: eight bytes, the storage a
// ZHLN::FVec2 holds, and the only 2D type in the engine's vocabulary -- a
// std::array<float, 2> would be a second spelling of the same eight bytes.
struct MaterialTextureTransform {
    ZHLN::FVec2   offset {0.0f, 0.0f};
    ZHLN::FVec2   scale {1.0f, 1.0f};
    float          rotation                                                   = 0.0f; // Radians, counter-clockwise in glTF UV space.
    uint32_t       texCoord                                                   = 0;
    constexpr bool operator==(const MaterialTextureTransform&) const noexcept = default;
};

// The lane types are the only spellings a float2/float3/float4 has in this
// header. A std::array<float, N> here would be a second spelling of the same
// bytes, and every crossing into the GPU layout -- the one place these values
// end up -- would need a hand-written conversion for it. The value types are the
// same size and alignment as the Jolt pods they stand in for, so this changes no
// struct's layout.
static_assert(
    sizeof(ZHLN::FVec2) == 8 && alignof(ZHLN::FVec2) == 4 && sizeof(ZHLN::FVec3) == 12 && alignof(ZHLN::FVec3) == 4 && sizeof(ZHLN::FVec4) == 16 &&
        alignof(ZHLN::FVec4) == 4,
    "the lane pods are the storage spelling; their geometry is the ABI"
);

enum class DrawFlags : uint32_t {
    None            = 0,
    ExcludeFromTLAS = 1 << 0,
    Skinned         = 1 << 1,
    VisibleInMain   = 1 << 2,
    VisibleInShadow = 1 << 3,
    Hidden          = 1 << 4,
    Viewmodel       = 1 << 5,
    // Background layer (Source's 3D-skybox world): rasterized into the shared
    // G-buffer by BackgroundGBufferPass with its clip depth remapped to the
    // far band [kSkyDepthSplit, 1] while the main world uses [0, kSkyDepthSplit]
    // -- Source's depth-range remap, so the map keeps every pixel it covers no
    // matter how close the background geometry sits. Never visible in the
    // shadow passes.
    Background = 1 << 6,
};

enum class CSGOperation : uint8_t { Difference = 0, Union = 1, Intersection = 2 };

struct CSGModifier {
    CSGOperation operation;
    std::string  operand_name;
};

struct DrawParams {
    ZHLN::Mat4x4  transform        = ZHLN::Mat4x4::Identity();
    ZHLN::Mat4x4  prevTransform    = ZHLN::Mat4x4::Identity();
    float        cullRadius       = 1.0f;
    ZHLN::FVec3 localCenter      = {0.0f, 0.0f, 0.0f};
    uint32_t     jointOffset      = 0;
    uint32_t     morphOffset      = 0;
    uint32_t     activeMorphCount = 0;
    ZHLN::FVec4 morphWeights     = {};
    DrawFlags    flags            = DrawFlags::None;

    BufferID skinnedVertexBuffer {};

    float roughness = -1.0f;
    float metallic  = -1.0f;

    ZHLN::FVec4 colorOverride    = {1.0f, 1.0f, 1.0f, -1.0f};
    ZHLN::FVec4 emissiveOverride = {0.0f, 0.0f, 0.0f, -1.0f};

    // Optional ambient cube (+X,-X,+Y,-Y,+Z,-Z linear radiance) for meshes without
    // baked lightmaps. Only read when hasAmbientCube is set.
    bool                        hasAmbientCube = false;
    FixedArray<ZHLN::FVec4, 6> ambientCube {};
};

struct DecalParams {
    ZHLN::Mat4x4 transform    = ZHLN::Mat4x4::Identity();
    ZHLN::Mat4x4 invTransform = ZHLN::Mat4x4::Identity();
    TextureID    albedoMap {};
    TextureID    normalMap {};
    float        roughness    = 0.5f;
    float        metallic     = 0.0f;
};

struct CullingStats {
    uint32_t TotalObjects      = 0;
    uint32_t CulledObjects     = 0;
    bool     EnableCulling     = true;
    bool     FreezeFrustum     = false;
    uint32_t TotalTriangles    = 0;
    uint32_t RenderedTriangles = 0;
};

} // namespace ZHLN

template <>
inline constexpr bool ZHLN::EnableEnumFlags<ZHLN::DrawFlags> = true;
