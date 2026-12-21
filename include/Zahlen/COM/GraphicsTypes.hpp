// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <Zahlen/COM/Types.hpp>
#include <Zahlen/Core/FixedArray.hpp>
#include <Zahlen/Core/COM/ArrayView.hpp>
#include <Zahlen/Core/Hash.hpp>
#include <Zahlen/Core/Reflection/Class.hpp>
#include <Zahlen/Core/Reflection/Core.hpp>
#include <Zahlen/Core/Reflection/Structs.hpp>
#include <Zahlen/Core/String.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include <Zahlen/Math/Vec4.hpp>
#include <Zahlen/Render/CapturedFrame.hpp>
#include <Zahlen/Render/GraphicsSettings.hpp>
#include <Zahlen/Render/Info.hpp>
#include <Zahlen/Render/Meshlet.hpp>
#include <Zahlen/Render/Types.hpp>
#include <Zahlen/Render/Vertex.hpp>
#include <array>
#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <ranges>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>

namespace ZHLN {
enum class SettingKind : uint8_t {
    Bool   = 0,
    Int32  = 1,
    UInt32 = 2,
    Float  = 3,
    Vec3   = 4,
    Vec4   = 5,
};

struct SettingEntry {
    COM::StringView  key {};
    uint64_t    keyHash = 0;
    SettingKind kind    = SettingKind::Bool;
    uint8_t     pad[3]  = {};
    uint32_t    raw[4]  = {};
};
static_assert(std::is_standard_layout_v<SettingEntry> && std::is_trivially_copyable_v<SettingEntry>);

extern void SETTING_KEY_EXCEEDS_CAPACITY();

template <typename Slice>
[[nodiscard]] consteval auto IsValidGraphicsSettingsSlice() noexcept -> bool {
    using S = std::remove_cvref_t<Slice>;

    if constexpr (!std::is_class_v<S> || !std::is_aggregate_v<S> || !std::is_default_constructible_v<S> ||
                  std::same_as<S, FVec3> || std::same_as<S, FVec4>) {
        return false;
    } else {
        const auto inspect = []<typename U>(auto&& self) consteval -> std::pair<bool, std::size_t> {
            bool        allSupported = true;
            bool        sawAny       = false;
            std::size_t leafCount    = 0;

            Reflect::ForEachDeclaredFieldType<U>([&]<typename Field>(std::string_view) consteval {
                sawAny = true;
                if constexpr (std::is_reference_v<Field> || std::is_const_v<Field>) {
                    allSupported = false;
                } else {
                    using F = std::remove_cvref_t<Field>;
                    if constexpr (std::same_as<F, bool> || std::same_as<F, int32_t> || std::same_as<F, uint32_t> ||
                                  std::same_as<F, float> || std::same_as<F, FVec3> || std::same_as<F, FVec4>) {
                        ++leafCount;
                    } else if constexpr (std::is_enum_v<F>) {
                        if constexpr (sizeof(std::underlying_type_t<F>) <= sizeof(uint32_t)) {
                            ++leafCount;
                        } else {
                            allSupported = false;
                        }
                    } else if constexpr (std::is_class_v<F> && std::is_aggregate_v<F> && std::is_default_constructible_v<F>) {
                        const auto [subOk, subCount] = self.template operator()<F>(self);
                        if (!subOk) {
                            allSupported = false;
                        }
                        leafCount += subCount;
                    } else {
                        allSupported = false;
                    }
                }
            });

            return {sawAny && allSupported, leafCount};
        };

        const auto [sliceOk, sliceLeaves] = inspect.template operator()<S>(inspect);
        const auto [rootOk, rootLeaves]   = inspect.template operator()<GraphicsSettings>(inspect);
        if (!sliceOk || !rootOk || sliceLeaves == 0 || rootLeaves == 0) {
            return false;
        }

        if constexpr (std::same_as<S, GraphicsSettings>) {
            return true;
        } else {
            std::size_t matches = 0;
            Reflect::ForEachDeclaredFieldType<GraphicsSettings>([&]<typename Field>(std::string_view) consteval {
                if constexpr (std::same_as<std::remove_cvref_t<Field>, S>) {
                    ++matches;
                }
            });
            return matches == 1;
        }
    }
}

template <typename Slice>
concept ValidGraphicsSettingsSlice = IsValidGraphicsSettingsSlice<Slice>();

static_assert(ValidGraphicsSettingsSlice<GraphicsSettings>, "GraphicsSettings contains a field type unsupported by SettingEntry.");

template <ValidGraphicsSettingsSlice Slice>
[[nodiscard]] consteval auto SliceSettingsLeafCount() noexcept -> std::size_t {
    using S = std::remove_cvref_t<Slice>;

    const auto countWalk = []<typename U>(auto&& self) consteval -> std::size_t {
        std::size_t count = 0;
        Reflect::ForEachDeclaredFieldType<U>([&]<typename Field>(std::string_view) consteval {
            using F = std::remove_cvref_t<Field>;
            if constexpr (std::same_as<F, bool> || std::same_as<F, int32_t> || std::same_as<F, uint32_t> ||
                          std::same_as<F, float> || std::same_as<F, FVec3> || std::same_as<F, FVec4>) {
                ++count;
            } else if constexpr (std::is_enum_v<F>) {
                if constexpr (sizeof(std::underlying_type_t<F>) <= sizeof(uint32_t)) {
                    ++count;
                }
            } else if constexpr (std::is_class_v<F> && std::is_aggregate_v<F>) {
                count += self.template operator()<F>(self);
            }
        });
        return count;
    };

    return countWalk.template operator()<S>(countWalk);
}

template <ValidGraphicsSettingsSlice Slice>
[[nodiscard]] consteval auto SliceSettingsSchema() noexcept
    -> std::array<SettingEntry, SliceSettingsLeafCount<Slice>()> {
    using S = std::remove_cvref_t<Slice>;

    struct PrefixBuf {
        char        chars[64] {};
        std::size_t size = 0;
    };

    const auto appendPrefix = [](const PrefixBuf& pfx, std::string_view name) consteval -> PrefixBuf {
        if (pfx.size + (pfx.size == 0u ? 0u : 1u) + name.size() >= sizeof(PrefixBuf {}.chars)) {
            SETTING_KEY_EXCEEDS_CAPACITY();
        }
        PrefixBuf out = pfx;
        if (out.size != 0u) {
            out.chars[out.size++] = '.';
        }
        for (char ch : name) {
            out.chars[out.size++] = ch;
        }
        out.chars[out.size] = '\0';
        return out;
    };

    PrefixBuf rootPrefix {};
    if constexpr (!std::same_as<S, GraphicsSettings>) {
        Reflect::ForEachDeclaredFieldType<GraphicsSettings>([&]<typename Field>(std::string_view name) consteval {
            if constexpr (std::same_as<std::remove_cvref_t<Field>, S>) {
                rootPrefix = appendPrefix(PrefixBuf {}, name);
            }
        });
    }

    std::array<SettingEntry, SliceSettingsLeafCount<Slice>()> schema {};
    std::size_t                                               index = 0;

    const auto populate = [&]<typename U>(auto&& self, const PrefixBuf& pfx) consteval -> void {
        Reflect::ForEachDeclaredFieldType<U>([&]<typename Field>(std::string_view name) consteval {
            using F              = std::remove_cvref_t<Field>;
            const PrefixBuf next = appendPrefix(pfx, name);

            if constexpr (std::same_as<F, bool> || std::same_as<F, int32_t> || std::same_as<F, uint32_t> ||
                          std::same_as<F, float> || std::same_as<F, FVec3> || std::same_as<F, FVec4> ||
                          (std::is_enum_v<F> && sizeof(std::conditional_t<std::is_enum_v<F>, F, uint32_t>) <= sizeof(uint32_t))) {
                const std::string_view stored =
                    Reflect::DefineStaticString(std::string_view(next.chars, next.size + 1u));
                const std::string_view view = stored.substr(0, next.size);

                SettingKind kind = SettingKind::Bool;
                if constexpr (std::same_as<F, bool>) {
                    kind = SettingKind::Bool;
                } else if constexpr (std::same_as<F, int32_t>) {
                    kind = SettingKind::Int32;
                } else if constexpr (std::same_as<F, uint32_t>) {
                    kind = SettingKind::UInt32;
                } else if constexpr (std::is_enum_v<F>) {
                    kind = std::is_signed_v<std::underlying_type_t<F>> ? SettingKind::Int32 : SettingKind::UInt32;
                } else if constexpr (std::same_as<F, float>) {
                    kind = SettingKind::Float;
                } else if constexpr (std::same_as<F, FVec3>) {
                    kind = SettingKind::Vec3;
                } else if constexpr (std::same_as<F, FVec4>) {
                    kind = SettingKind::Vec4;
                }

                schema[index++] = SettingEntry {
                    .key     = COM::StringView(view),
                    .keyHash = ZHLN::Hash64(view),
                    .kind    = kind,
                };
            } else if constexpr (std::is_class_v<F> && std::is_aggregate_v<F>) {
                self.template operator()<F>(self, next);
            }
        });
    };

    populate.template operator()<S>(populate, rootPrefix);
    return schema;
}

template <ValidGraphicsSettingsSlice Slice>
[[nodiscard]] constexpr auto PackSliceSettings(const Slice& slice) noexcept
    -> std::array<SettingEntry, SliceSettingsLeafCount<Slice>()> {
    std::array<SettingEntry, SliceSettingsLeafCount<Slice>()> packed = SliceSettingsSchema<Slice>();
    std::size_t                                               index  = 0;

    const auto packWalk = [&](auto&& self, const auto& obj) noexcept -> void {
        Reflect::ForEachFieldWithName(obj, [&](std::string_view, const auto& field) noexcept {
            using U = std::remove_cvref_t<decltype(field)>;
            if constexpr (std::same_as<U, bool>) {
                packed[index++].raw[0] = field ? 1u : 0u;
            } else if constexpr (std::same_as<U, int32_t>) {
                packed[index++].raw[0] = std::bit_cast<uint32_t>(field);
            } else if constexpr (std::same_as<U, uint32_t>) {
                packed[index++].raw[0] = field;
            } else if constexpr (std::is_enum_v<U>) {
                if constexpr (sizeof(std::underlying_type_t<U>) <= sizeof(uint32_t)) {
                    using Underlying = std::underlying_type_t<U>;
                    if constexpr (std::is_signed_v<Underlying>) {
                        packed[index++].raw[0] = std::bit_cast<uint32_t>(static_cast<int32_t>(std::to_underlying(field)));
                    } else {
                        packed[index++].raw[0] = static_cast<uint32_t>(std::to_underlying(field));
                    }
                }
            } else if constexpr (std::same_as<U, float>) {
                packed[index++].raw[0] = std::bit_cast<uint32_t>(field);
            } else if constexpr (std::same_as<U, FVec3>) {
                SettingEntry& dst = packed[index++];
                dst.raw[0]        = std::bit_cast<uint32_t>(field.x);
                dst.raw[1]        = std::bit_cast<uint32_t>(field.y);
                dst.raw[2]        = std::bit_cast<uint32_t>(field.z);
            } else if constexpr (std::same_as<U, FVec4>) {
                SettingEntry& dst = packed[index++];
                dst.raw[0]        = std::bit_cast<uint32_t>(field.x);
                dst.raw[1]        = std::bit_cast<uint32_t>(field.y);
                dst.raw[2]        = std::bit_cast<uint32_t>(field.z);
                dst.raw[3]        = std::bit_cast<uint32_t>(field.w);
            } else if constexpr (std::is_class_v<U> && std::is_aggregate_v<U>) {
                self(self, field);
            }
        });
    };

    packWalk(packWalk, slice);
    return packed;
}

template <ValidGraphicsSettingsSlice Slice>
constexpr auto UnpackSliceSettings(Slice& dst, std::span<const SettingEntry> entries) noexcept -> bool {
    constexpr auto kSchema    = SliceSettingsSchema<Slice>();
    bool           anyApplied = false;

    for (const SettingEntry& entry : entries) {
        const uint64_t targetHash = entry.keyHash != 0
                                        ? entry.keyHash
                                        : ZHLN::Hash64(std::string_view(entry.key.data, entry.key.size));
        std::size_t index   = 0;
        bool        applied = false;

        const auto unpackWalk = [&](auto&& self, auto& obj) noexcept -> void {
            Reflect::ForEachFieldWithName(obj, [&](std::string_view, auto& field) noexcept {
                using U = std::remove_cvref_t<decltype(field)>;
                constexpr bool kIsLeaf =
                    std::same_as<U, bool> || std::same_as<U, int32_t> || std::same_as<U, uint32_t> ||
                    std::same_as<U, float> || std::same_as<U, FVec3> || std::same_as<U, FVec4> ||
                    (std::is_enum_v<U> && sizeof(std::conditional_t<std::is_enum_v<U>, U, uint32_t>) <= sizeof(uint32_t));

                if constexpr (kIsLeaf) {
                    const SettingEntry& schema = kSchema[index++];
                    if (!applied && schema.keyHash == targetHash &&
                        (entry.key.size == 0 || std::string_view(entry.key) == std::string_view(schema.key))) {
                        if constexpr (std::same_as<U, bool>) {
                            if (entry.kind == SettingKind::Bool) {
                                field   = (entry.raw[0] != 0u);
                                applied = true;
                            }
                        } else if constexpr (std::same_as<U, int32_t>) {
                            if (entry.kind == SettingKind::Int32 || entry.kind == SettingKind::UInt32) {
                                field   = std::bit_cast<int32_t>(entry.raw[0]);
                                applied = true;
                            }
                        } else if constexpr (std::same_as<U, uint32_t>) {
                            if (entry.kind == SettingKind::UInt32 || entry.kind == SettingKind::Int32) {
                                field   = entry.raw[0];
                                applied = true;
                            }
                        } else if constexpr (std::is_enum_v<U>) {
                            if (entry.kind == SettingKind::UInt32 || entry.kind == SettingKind::Int32) {
                                using Underlying = std::underlying_type_t<U>;
                                if constexpr (std::is_signed_v<Underlying>) {
                                    field = static_cast<U>(static_cast<Underlying>(std::bit_cast<int32_t>(entry.raw[0])));
                                } else {
                                    field = static_cast<U>(static_cast<Underlying>(entry.raw[0]));
                                }
                                applied = true;
                            }
                        } else if constexpr (std::same_as<U, float>) {
                            if (entry.kind == SettingKind::Float) {
                                field   = std::bit_cast<float>(entry.raw[0]);
                                applied = true;
                            }
                        } else if constexpr (std::same_as<U, FVec3>) {
                            if (entry.kind == SettingKind::Vec3) {
                                field.x = std::bit_cast<float>(entry.raw[0]);
                                field.y = std::bit_cast<float>(entry.raw[1]);
                                field.z = std::bit_cast<float>(entry.raw[2]);
                                applied = true;
                            }
                        } else if constexpr (std::same_as<U, FVec4>) {
                            if (entry.kind == SettingKind::Vec4) {
                                field.x = std::bit_cast<float>(entry.raw[0]);
                                field.y = std::bit_cast<float>(entry.raw[1]);
                                field.z = std::bit_cast<float>(entry.raw[2]);
                                field.w = std::bit_cast<float>(entry.raw[3]);
                                applied = true;
                            }
                        }
                    }
                } else if constexpr (std::is_class_v<U> && std::is_aggregate_v<U>) {
                    self(self, field);
                }
            });
        };

        unpackWalk(unpackWalk, dst);
        anyApplied = anyApplied || applied;
    }
    return anyApplied;
}

template <ValidGraphicsSettingsSlice Slice>
[[nodiscard]] constexpr auto FindSliceSetting(const Slice& src, uint64_t keyHash) noexcept -> COM::Option<SettingEntry> {
    constexpr auto kSchema     = SliceSettingsSchema<Slice>();
    std::size_t    targetIndex = kSchema.size();
    for (std::size_t i = 0; i < kSchema.size(); ++i) {
        if (kSchema[i].keyHash == keyHash) {
            targetIndex = i;
            break;
        }
    }
    if (targetIndex == kSchema.size()) {
        return {};
    }

    COM::Option<SettingEntry> found {};
    std::size_t          index = 0;

    const auto findWalk = [&](auto&& self, const auto& obj) noexcept -> void {
        Reflect::ForEachFieldWithName(obj, [&](std::string_view, const auto& field) noexcept {
            if (found.HasValue()) {
                return;
            }
            using U = std::remove_cvref_t<decltype(field)>;
            constexpr bool kIsLeaf =
                std::same_as<U, bool> || std::same_as<U, int32_t> || std::same_as<U, uint32_t> ||
                std::same_as<U, float> || std::same_as<U, FVec3> || std::same_as<U, FVec4> ||
                (std::is_enum_v<U> && sizeof(std::conditional_t<std::is_enum_v<U>, U, uint32_t>) <= sizeof(uint32_t));

            if constexpr (kIsLeaf) {
                if (index++ == targetIndex) {
                    SettingEntry entry = kSchema[targetIndex];
                    if constexpr (std::same_as<U, bool>) {
                        entry.raw[0] = field ? 1u : 0u;
                    } else if constexpr (std::same_as<U, int32_t>) {
                        entry.raw[0] = std::bit_cast<uint32_t>(field);
                    } else if constexpr (std::same_as<U, uint32_t>) {
                        entry.raw[0] = field;
                    } else if constexpr (std::is_enum_v<U>) {
                        using Underlying = std::underlying_type_t<U>;
                        if constexpr (std::is_signed_v<Underlying>) {
                            entry.raw[0] = std::bit_cast<uint32_t>(static_cast<int32_t>(std::to_underlying(field)));
                        } else {
                            entry.raw[0] = static_cast<uint32_t>(std::to_underlying(field));
                        }
                    } else if constexpr (std::same_as<U, float>) {
                        entry.raw[0] = std::bit_cast<uint32_t>(field);
                    } else if constexpr (std::same_as<U, FVec3>) {
                        entry.raw[0] = std::bit_cast<uint32_t>(field.x);
                        entry.raw[1] = std::bit_cast<uint32_t>(field.y);
                        entry.raw[2] = std::bit_cast<uint32_t>(field.z);
                    } else if constexpr (std::same_as<U, FVec4>) {
                        entry.raw[0] = std::bit_cast<uint32_t>(field.x);
                        entry.raw[1] = std::bit_cast<uint32_t>(field.y);
                        entry.raw[2] = std::bit_cast<uint32_t>(field.z);
                        entry.raw[3] = std::bit_cast<uint32_t>(field.w);
                    }
                    found = entry;
                }
            } else if constexpr (std::is_class_v<U> && std::is_aggregate_v<U>) {
                self(self, field);
            }
        });
    };

    findWalk(findWalk, src);
    return found;
}

// Copied diagnostic strings; no borrowed std::string_view crosses COM.
struct GraphicsDeviceInfo {
    String64           rendererName;
    String256          gpuName;
    PhysicalDeviceType deviceType           = PhysicalDeviceType::Other;
    PresentationMode   presentationMode     = PresentationMode::OffscreenOnly;
    PacingPolicy       pacingPolicy         = PacingPolicy::LegacyVBlank;
    bool               meshShadingSupported = false;
    bool               meshShadingActive    = false;
    bool               rayTracingSupported  = false;
};
static_assert(std::is_standard_layout_v<GraphicsDeviceInfo> && std::is_trivially_copyable_v<GraphicsDeviceInfo>);

struct Texture2DCreateInfo {
    Extent2D              extent {};
    COM::Span<const std::byte> pixels {};
    TextureFormat         format = TextureFormat::RGBA8_SRGB;
    MipMode               mips   = MipMode::Generate;
};

struct TextureCubeCreateInfo {
    COM::Span<const std::byte> faces[6] {};
    uint32_t faceSize = 0;
};
struct EnvironmentRadianceInfo {
    COM::Span<const float>               rgba {};
    COM::Span<const float>               lightingRgba {};
    COM::Span<const FixedArray<float, 3>> diffuseSH {};
    Extent2D extent {};
    uint64_t contentHash = 0;
    bool renderSkybox = false;
};
static_assert(std::is_standard_layout_v<Texture2DCreateInfo> && std::is_trivially_copyable_v<Texture2DCreateInfo>);
static_assert(std::is_standard_layout_v<TextureCubeCreateInfo> && std::is_trivially_copyable_v<TextureCubeCreateInfo>);
static_assert(std::is_standard_layout_v<EnvironmentRadianceInfo> && std::is_trivially_copyable_v<EnvironmentRadianceInfo>);

// `pixels` arrives AddRef'd; adopt it with `COM::AdoptArrayView<uint8_t>`. Rows
// are tightly packed at `BytesPerPixel(format)` per texel.
struct CapturedImage {
    Extent2D                  extent {};
    PixelFormat               format = PixelFormat::Rgba8;
    COM::IArrayView<uint8_t>* pixels = nullptr;
};
static_assert(std::is_standard_layout_v<CapturedImage> && std::is_trivially_copyable_v<CapturedImage>);

// Fixed-layout, chainable mesh stream view shared by direct GPU upload
// (<Zahlen/Render/MeshUpload.hpp>, via `MeshUpload::Streams`) and
// `ISceneResourceCache::AcquireStreams` (also aliased as
// `SceneCache::MeshStreams`).
// `positions` is required; `indexSize` is 0 (unindexed), 2 (uint16_t), or 4
// (uint32_t). Optional pre-cooked meshlet spans must either all be empty or all
// populated; if empty and `buildMeshlets == true`, `ISceneResourceCache` cooks
// them via zahlen_meshlet (`MeshUpload::Upload` never invokes meshlet cooking).
struct MeshStreams {
    COM::Span<const VertexPosition>     positions {};
    COM::Span<const VertexTangentFrame> tangentFrames {};
    COM::Span<const VertexSurface>      surfaces {};
    COM::Span<const VertexSkin>         skin {};
    COM::Span<const std::byte>          indices {};
    uint8_t                             indexSize     = 0;
    bool                                buildBLAS     = true;
    bool                                buildMeshlets = false;
    uint8_t                             reserved0     = 0;
    COM::Span<const Render::Meshlet>    meshlets {};
    COM::Span<const uint32_t>           meshletVertices {};
    COM::Span<const uint8_t>            meshletTriangles {};

    [[nodiscard]] static constexpr auto Unindexed(
        std::span<const VertexPosition>     positions,
        std::span<const VertexTangentFrame> tangentFrames = {},
        std::span<const VertexSurface>      surfaces      = {},
        std::span<const VertexSkin>         skin          = {}
    ) noexcept -> MeshStreams {
        return {.positions = positions, .tangentFrames = tangentFrames, .surfaces = surfaces, .skin = skin};
    }

    [[nodiscard]] static auto Indexed16(
        std::span<const VertexPosition>     positions,
        std::span<const uint16_t>           indices16,
        std::span<const VertexTangentFrame> tangentFrames = {},
        std::span<const VertexSurface>      surfaces      = {},
        std::span<const VertexSkin>         skin          = {}
    ) noexcept -> MeshStreams {
        const auto bytes = std::as_bytes(indices16);
        return {
            .positions     = positions,
            .tangentFrames = tangentFrames,
            .surfaces      = surfaces,
            .skin          = skin,
            .indices       = bytes,
            .indexSize     = 2,
        };
    }

    [[nodiscard]] static auto Indexed32(
        std::span<const VertexPosition>     positions,
        std::span<const uint32_t>           indices32,
        std::span<const VertexTangentFrame> tangentFrames = {},
        std::span<const VertexSurface>      surfaces      = {},
        std::span<const VertexSkin>         skin          = {}
    ) noexcept -> MeshStreams {
        const auto bytes = std::as_bytes(indices32);
        return {
            .positions     = positions,
            .tangentFrames = tangentFrames,
            .surfaces      = surfaces,
            .skin          = skin,
            .indices       = bytes,
            .indexSize     = 4,
        };
    }

    // Chooses Unindexed when `indices32` is empty and Indexed32 otherwise.
    [[nodiscard]] static auto From(
        std::span<const VertexPosition>     positions,
        std::span<const uint32_t>           indices32,
        std::span<const VertexTangentFrame> tangentFrames = {},
        std::span<const VertexSurface>      surfaces      = {},
        std::span<const VertexSkin>         skin          = {}
    ) noexcept -> MeshStreams {
        if (indices32.empty()) {
            return Unindexed(positions, tangentFrames, surfaces, skin);
        }
        return Indexed32(positions, indices32, tangentFrames, surfaces, skin);
    }

    // Attaches pre-cooked meshlet spans without copying or invoking BuildMeshlets.
    [[nodiscard]] constexpr auto WithMeshlets(
        std::span<const Render::Meshlet> descriptors,
        std::span<const uint32_t>        vertices,
        std::span<const uint8_t>         triangles
    ) const noexcept -> MeshStreams {
        MeshStreams copy      = *this;
        copy.meshlets         = descriptors;
        copy.meshletVertices  = vertices;
        copy.meshletTriangles = triangles;
        return copy;
    }

    [[nodiscard]] auto WithMeshlets(const MeshletBuildResult& built) const noexcept -> MeshStreams {
        return WithMeshlets(built.meshlets, built.vertices, built.triangles);
    }
};
static_assert(std::is_standard_layout_v<MeshStreams> && std::is_trivially_copyable_v<MeshStreams>);

namespace TemplatedDetail {

template <std::ranges::contiguous_range R>
    requires TexturePixelElement<std::ranges::range_value_t<R>>
[[nodiscard]] auto PackTexture2D(
    Extent2D      extent,
    const R&      pixels,
    TextureFormat format,
    MipMode       mips
) noexcept -> COM::Result<Texture2DCreateInfo> {
    using Elem = std::remove_cv_t<std::ranges::range_value_t<R>>;
    if (!TextureElementMatchesFormat<Elem>(format)) {
        return COM::Error::InvalidArgument;
    }
    const auto bytes = std::as_bytes(std::span {std::ranges::data(pixels), std::ranges::size(pixels)});
    return Texture2DCreateInfo {
        .extent = extent,
        .pixels = COM::Span<const std::byte>(bytes.data(), bytes.size()),
        .format = format,
        .mips   = mips,
    };
}

} // namespace TemplatedDetail
}
