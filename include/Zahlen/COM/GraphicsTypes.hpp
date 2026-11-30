// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <Zahlen/COM/Types.hpp>
#include <Zahlen/Core/Hash.hpp>
#include <Zahlen/Core/Reflection/Structs.hpp>
#include <Zahlen/Core/String.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include <Zahlen/Render/CapturedFrame.hpp>
#include <Zahlen/Render/GraphicsSettings.hpp>
#include <Zahlen/Render/Info.hpp>
#include <array>
#include <bit>
#include <concepts>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>

namespace ZHLN::COM {
enum class SettingKind : uint8_t {
    Bool   = 0,
    Int32  = 1,
    UInt32 = 2,
    Float  = 3,
    Vec3   = 4,
    Vec4   = 5,
};

struct SettingEntry {
    StringView  key {};
    uint64_t    keyHash = 0;
    SettingKind kind    = SettingKind::Bool;
    uint8_t     pad[3]  = {};
    uint32_t    raw[4]  = {};
};
static_assert(std::is_standard_layout_v<SettingEntry> && std::is_trivially_copyable_v<SettingEntry>);

namespace TemplatedDetail {

template <typename T>
consteval auto IsSettingLeaf() noexcept -> bool {
    using U = std::remove_cvref_t<T>;
    if constexpr (std::same_as<U, bool> || std::same_as<U, int32_t> || std::same_as<U, uint32_t> ||
                  std::same_as<U, float> || std::same_as<U, FVec3> || std::same_as<U, FVec4>) {
        return true;
    } else if constexpr (std::is_enum_v<U>) {
        return sizeof(std::underlying_type_t<U>) <= sizeof(uint32_t);
    } else {
        return false;
    }
}

template <typename T>
consteval auto IsSettingAggregate() noexcept -> bool {
    using U = std::remove_cvref_t<T>;
    return std::is_class_v<U> && std::is_aggregate_v<U> && !IsSettingLeaf<U>();
}

extern void SETTING_KEY_EXCEEDS_CAPACITY();

template <typename T>
consteval auto AllSettingFieldsSupported() noexcept -> bool {
    bool                   allSupported = true;
    bool                   sawAny       = false;
    std::remove_cvref_t<T> probe {};
    Reflect::ForEachDataMemberWithMeta(probe, [&]<auto, typename FieldType>(std::string_view, const FieldType&) {
        sawAny = true;
        if constexpr (IsSettingLeaf<FieldType>()) {
            // Supported leaf scalar, enum, or vector.
        } else if constexpr (IsSettingAggregate<FieldType>()) {
            if (!AllSettingFieldsSupported<FieldType>()) {
                allSupported = false;
            }
        } else {
            allSupported = false;
        }
    });
    return sawAny && allSupported;
}

template <typename T>
consteval auto CountSettingLeaves() noexcept -> std::size_t {
    std::size_t count = 0;
    std::remove_cvref_t<T> probe {};
    Reflect::ForEachDataMemberWithMeta(probe, [&]<auto, typename FieldType>(std::string_view, const FieldType&) {
        if constexpr (IsSettingLeaf<FieldType>()) {
            ++count;
        } else if constexpr (IsSettingAggregate<FieldType>()) {
            count += CountSettingLeaves<FieldType>();
        }
    });
    return count;
}

template <typename Slice>
consteval auto SettingSlicePrefix() noexcept -> std::string_view {
    using S = std::remove_cvref_t<Slice>;
    if constexpr (std::same_as<S, GraphicsSettings>) {
        return "";
    } else {
        std::string_view found {};
        std::size_t      matches = 0;
        GraphicsSettings probe {};
        Reflect::ForEachDataMemberWithMeta(probe, [&]<auto, typename FieldType>(std::string_view name, const FieldType&) {
            if constexpr (std::same_as<std::remove_cvref_t<FieldType>, S>) {
                found = name;
                ++matches;
            }
        });
        return matches == 1 ? found : std::string_view {};
    }
}

template <typename Slice>
consteval auto IsValidSettingSlice() noexcept -> bool {
    using S = std::remove_cvref_t<Slice>;
    if constexpr (!std::is_class_v<S> || !std::is_aggregate_v<S>) {
        return false;
    } else if constexpr (!AllSettingFieldsSupported<S>() || !AllSettingFieldsSupported<GraphicsSettings>()) {
        return false;
    } else if constexpr (std::same_as<S, GraphicsSettings>) {
        return CountSettingLeaves<S>() > 0;
    } else {
        return !SettingSlicePrefix<S>().empty() && CountSettingLeaves<S>() > 0;
    }
}

struct SettingKeyRecord {
    char        chars[64] {};
    std::size_t size = 0;
    uint64_t    hash = 0;

    [[nodiscard]] constexpr auto View() const noexcept -> StringView {
        return StringView {chars, size};
    }
};

consteval auto MakeSettingKeyRecord(std::string_view prefix, std::string_view name) noexcept -> SettingKeyRecord {
    const std::size_t needed = prefix.size() + (prefix.empty() ? 0u : 1u) + name.size();
    if (needed >= sizeof(SettingKeyRecord {}.chars)) {
        SETTING_KEY_EXCEEDS_CAPACITY();
    }
    SettingKeyRecord rec {};
    std::size_t      pos = 0;
    if (!prefix.empty()) {
        for (char ch : prefix) {
            rec.chars[pos++] = ch;
        }
        rec.chars[pos++] = '.';
    }
    for (char ch : name) {
        rec.chars[pos++] = ch;
    }
    rec.chars[pos] = '\0';
    rec.size       = pos;
    rec.hash       = ZHLN::Hash64(std::string_view(rec.chars, rec.size));
    return rec;
}

template <typename T, std::size_t N>
consteval void PopulateSettingKeys(std::string_view prefix, std::array<SettingKeyRecord, N>& out, std::size_t& index) noexcept {
    std::remove_cvref_t<T> probe {};
    Reflect::ForEachDataMemberWithMeta(probe, [&]<auto, typename FieldType>(std::string_view name, const FieldType&) {
        if constexpr (IsSettingLeaf<FieldType>()) {
            out[index++] = MakeSettingKeyRecord(prefix, name);
        } else if constexpr (IsSettingAggregate<FieldType>()) {
            const SettingKeyRecord subPrefix = MakeSettingKeyRecord(prefix, name);
            PopulateSettingKeys<FieldType>(std::string_view(subPrefix.chars, subPrefix.size), out, index);
        }
    });
}

template <typename Slice>
consteval auto BuildSettingKeyTable() noexcept -> std::array<SettingKeyRecord, CountSettingLeaves<Slice>()> {
    std::array<SettingKeyRecord, CountSettingLeaves<Slice>()> table {};
    std::size_t                                               index = 0;
    PopulateSettingKeys<Slice>(SettingSlicePrefix<Slice>(), table, index);
    return table;
}

template <typename Slice>
inline constexpr auto kSettingKeyTable = BuildSettingKeyTable<std::remove_cvref_t<Slice>>();

template <typename FieldType>
constexpr auto PackSettingLeaf(const SettingKeyRecord& key, const FieldType& value) noexcept -> SettingEntry {
    using U = std::remove_cvref_t<FieldType>;
    SettingEntry entry {
        .key     = key.View(),
        .keyHash = key.hash,
    };
    if constexpr (std::same_as<U, bool>) {
        entry.kind   = SettingKind::Bool;
        entry.raw[0] = value ? 1u : 0u;
    } else if constexpr (std::same_as<U, int32_t>) {
        entry.kind   = SettingKind::Int32;
        entry.raw[0] = std::bit_cast<uint32_t>(value);
    } else if constexpr (std::same_as<U, uint32_t>) {
        entry.kind   = SettingKind::UInt32;
        entry.raw[0] = value;
    } else if constexpr (std::is_enum_v<U>) {
        using Underlying = std::underlying_type_t<U>;
        if constexpr (std::is_signed_v<Underlying>) {
            entry.kind   = SettingKind::Int32;
            entry.raw[0] = std::bit_cast<uint32_t>(static_cast<int32_t>(std::to_underlying(value)));
        } else {
            entry.kind   = SettingKind::UInt32;
            entry.raw[0] = static_cast<uint32_t>(std::to_underlying(value));
        }
    } else if constexpr (std::same_as<U, float>) {
        entry.kind   = SettingKind::Float;
        entry.raw[0] = std::bit_cast<uint32_t>(value);
    } else if constexpr (std::same_as<U, FVec3>) {
        entry.kind   = SettingKind::Vec3;
        entry.raw[0] = std::bit_cast<uint32_t>(value.x);
        entry.raw[1] = std::bit_cast<uint32_t>(value.y);
        entry.raw[2] = std::bit_cast<uint32_t>(value.z);
    } else if constexpr (std::same_as<U, FVec4>) {
        entry.kind   = SettingKind::Vec4;
        entry.raw[0] = std::bit_cast<uint32_t>(value.x);
        entry.raw[1] = std::bit_cast<uint32_t>(value.y);
        entry.raw[2] = std::bit_cast<uint32_t>(value.z);
        entry.raw[3] = std::bit_cast<uint32_t>(value.w);
    }
    return entry;
}

template <typename FieldType>
constexpr auto UnpackSettingLeaf(FieldType& dst, const SettingEntry& entry) noexcept -> bool {
    using U = std::remove_cvref_t<FieldType>;
    if constexpr (std::same_as<U, bool>) {
        if (entry.kind != SettingKind::Bool) return false;
        dst = (entry.raw[0] != 0u);
        return true;
    } else if constexpr (std::same_as<U, int32_t>) {
        if (entry.kind != SettingKind::Int32 && entry.kind != SettingKind::UInt32) return false;
        dst = std::bit_cast<int32_t>(entry.raw[0]);
        return true;
    } else if constexpr (std::same_as<U, uint32_t>) {
        if (entry.kind != SettingKind::UInt32 && entry.kind != SettingKind::Int32) return false;
        dst = entry.raw[0];
        return true;
    } else if constexpr (std::is_enum_v<U>) {
        if (entry.kind != SettingKind::UInt32 && entry.kind != SettingKind::Int32) return false;
        using Underlying = std::underlying_type_t<U>;
        if constexpr (std::is_signed_v<Underlying>) {
            dst = static_cast<U>(static_cast<Underlying>(std::bit_cast<int32_t>(entry.raw[0])));
        } else {
            dst = static_cast<U>(static_cast<Underlying>(entry.raw[0]));
        }
        return true;
    } else if constexpr (std::same_as<U, float>) {
        if (entry.kind != SettingKind::Float) return false;
        dst = std::bit_cast<float>(entry.raw[0]);
        return true;
    } else if constexpr (std::same_as<U, FVec3>) {
        if (entry.kind != SettingKind::Vec3) return false;
        dst.x = std::bit_cast<float>(entry.raw[0]);
        dst.y = std::bit_cast<float>(entry.raw[1]);
        dst.z = std::bit_cast<float>(entry.raw[2]);
        return true;
    } else if constexpr (std::same_as<U, FVec4>) {
        if (entry.kind != SettingKind::Vec4) return false;
        dst.x = std::bit_cast<float>(entry.raw[0]);
        dst.y = std::bit_cast<float>(entry.raw[1]);
        dst.z = std::bit_cast<float>(entry.raw[2]);
        dst.w = std::bit_cast<float>(entry.raw[3]);
        return true;
    } else {
        return false;
    }
}

[[nodiscard]] constexpr auto SettingRawEquals(const SettingEntry& a, const SettingEntry& b) noexcept -> bool {
    return a.kind == b.kind && a.raw[0] == b.raw[0] && a.raw[1] == b.raw[1] && a.raw[2] == b.raw[2] && a.raw[3] == b.raw[3];
}

template <typename RootSlice, typename T>
constexpr void PackSettingsWalk(const T& obj, SettingEntry* out, std::size_t& index) noexcept {
    Reflect::ForEachDataMemberWithMeta(obj, [&]<auto, typename FieldType>(std::string_view, const FieldType& field) {
        if constexpr (IsSettingLeaf<FieldType>()) {
            out[index] = PackSettingLeaf(kSettingKeyTable<RootSlice>[index], field);
            ++index;
        } else if constexpr (IsSettingAggregate<FieldType>()) {
            PackSettingsWalk<RootSlice>(field, out, index);
        }
    });
}

template <typename RootSlice, typename T>
constexpr void UnpackSingleSettingWalk(T& obj, const SettingEntry& entry, std::size_t& index, bool& applied) noexcept {
    const uint64_t targetHash = entry.keyHash != 0
                                    ? entry.keyHash
                                    : ZHLN::Hash64(std::string_view(entry.key.data, entry.key.size));
    Reflect::ForEachDataMemberWithMeta(obj, [&]<auto, typename FieldType>(std::string_view, FieldType& field) {
        if constexpr (IsSettingLeaf<FieldType>()) {
            const auto& key = kSettingKeyTable<RootSlice>[index++];
            if (!applied && key.hash == targetHash &&
                (entry.key.size == 0 || std::string_view(entry.key) == std::string_view(key.View()))) {
                applied = UnpackSettingLeaf(field, entry);
            }
        } else if constexpr (IsSettingAggregate<FieldType>()) {
            UnpackSingleSettingWalk<RootSlice>(field, entry, index, applied);
        }
    });
}

template <typename RootSlice, typename T>
constexpr void FindSettingWalk(const T& obj, uint64_t keyHash, std::size_t& index, Option<SettingEntry>& found) noexcept {
    Reflect::ForEachDataMemberWithMeta(obj, [&]<auto, typename FieldType>(std::string_view, const FieldType& field) {
        if constexpr (IsSettingLeaf<FieldType>()) {
            const auto& key = kSettingKeyTable<RootSlice>[index++];
            if (!found.HasValue() && key.hash == keyHash) {
                found = PackSettingLeaf(key, field);
            }
        } else if constexpr (IsSettingAggregate<FieldType>()) {
            FindSettingWalk<RootSlice>(field, keyHash, index, found);
        }
    });
}

} // namespace TemplatedDetail

template <typename Slice>
concept ValidGraphicsSettingsSlice = TemplatedDetail::IsValidSettingSlice<Slice>();

static_assert(ValidGraphicsSettingsSlice<GraphicsSettings>, "GraphicsSettings contains a field type unsupported by SettingEntry.");

template <ValidGraphicsSettingsSlice Slice>
[[nodiscard]] constexpr auto PackSliceSettings(const Slice& slice) noexcept
    -> std::array<SettingEntry, TemplatedDetail::CountSettingLeaves<Slice>()> {
    std::array<SettingEntry, TemplatedDetail::CountSettingLeaves<Slice>()> packed {};
    std::size_t                                                            index = 0;
    TemplatedDetail::PackSettingsWalk<Slice>(slice, packed.data(), index);
    return packed;
}

template <ValidGraphicsSettingsSlice Slice>
constexpr auto UnpackSliceSettings(Slice& dst, std::span<const SettingEntry> entries) noexcept -> bool {
    bool anyApplied = false;
    for (const SettingEntry& entry : entries) {
        std::size_t index   = 0;
        bool        applied = false;
        TemplatedDetail::UnpackSingleSettingWalk<Slice>(dst, entry, index, applied);
        anyApplied = anyApplied || applied;
    }
    return anyApplied;
}

template <ValidGraphicsSettingsSlice Slice>
[[nodiscard]] constexpr auto FindSliceSetting(const Slice& src, uint64_t keyHash) noexcept -> Option<SettingEntry> {
    std::size_t          index = 0;
    Option<SettingEntry> found {};
    TemplatedDetail::FindSettingWalk<Slice>(src, keyHash, index, found);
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

struct TextureCubeCreateInfo {
    Span<const std::byte> faces[6] {};
    uint32_t faceSize = 0;
};
struct RenderTextureCreateInfo {
    Extent2D extent {};
    bool hdr = false;
};
struct EnvironmentRadianceInfo {
    Span<const float> rgba {};
    Span<const float> lightingRgba {};
    Span<const std::array<float, 3>> diffuseSH {};
    Extent2D extent {};
    uint64_t contentHash = 0;
    bool renderSkybox = false;
};
struct CaptureInfo {
    Extent2D extent {};
    PixelFormat format = PixelFormat::Rgba8;
    FrameCaptureMetrics metrics {};
    uint64_t byteCount = 0;
};
static_assert(std::is_standard_layout_v<TextureCubeCreateInfo> && std::is_trivially_copyable_v<TextureCubeCreateInfo>);
static_assert(std::is_standard_layout_v<RenderTextureCreateInfo> && std::is_trivially_copyable_v<RenderTextureCreateInfo>);
static_assert(std::is_standard_layout_v<EnvironmentRadianceInfo> && std::is_trivially_copyable_v<EnvironmentRadianceInfo>);
static_assert(std::is_standard_layout_v<CaptureInfo> && std::is_trivially_copyable_v<CaptureInfo>);
}
