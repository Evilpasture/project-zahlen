// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <Zahlen/COM/Types.hpp>
#include <Zahlen/Core/Description.hpp>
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
#include <optional>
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

// Key and keyHash are always paired at construction through `Make(...)` so they
// cannot disagree; downstream consumers read `KeyHash()` directly without
// re-hashing `Key()`.
class SettingEntry {
  public:
    constexpr SettingEntry() noexcept = default;

    [[nodiscard]] static constexpr auto Make(
        std::string_view key, SettingKind kind, const uint32_t (&raw)[4]
    ) noexcept -> SettingEntry {
        SettingEntry entry {};
        entry._key     = COM::StringView(key);
        entry._keyHash = Hash64(key);
        entry._kind    = kind;
        entry._raw[0]  = raw[0];
        entry._raw[1]  = raw[1];
        entry._raw[2]  = raw[2];
        entry._raw[3]  = raw[3];
        return entry;
    }

    [[nodiscard]] static constexpr auto Make(std::string_view key, SettingKind kind) noexcept -> SettingEntry {
        const uint32_t zero[4] {};
        return Make(key, kind, zero);
    }

    [[nodiscard]] constexpr auto Key() const noexcept -> COM::StringView { return _key; }
    [[nodiscard]] constexpr auto KeyHash() const noexcept -> uint64_t { return _keyHash; }
    [[nodiscard]] constexpr auto Kind() const noexcept -> SettingKind { return _kind; }
    [[nodiscard]] constexpr auto Raw(std::size_t index) const noexcept -> uint32_t { return _raw[index]; }

    [[nodiscard]] constexpr auto WithRaw(const uint32_t (&raw)[4]) const noexcept -> SettingEntry {
        SettingEntry copy = *this;
        copy._raw[0]      = raw[0];
        copy._raw[1]      = raw[1];
        copy._raw[2]      = raw[2];
        copy._raw[3]      = raw[3];
        return copy;
    }

  private:
    COM::StringView _key {};
    uint64_t        _keyHash = 0;
    SettingKind     _kind    = SettingKind::Bool;
    uint8_t         _pad[3]  = {};
    uint32_t        _raw[4]  = {};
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

                schema[index++] = SettingEntry::Make(view, kind);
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
    constexpr auto kSchema                                           = SliceSettingsSchema<Slice>();
    std::array<SettingEntry, SliceSettingsLeafCount<Slice>()> packed = kSchema;
    std::size_t                                               index  = 0;

    const auto packWalk = [&](auto&& self, const auto& obj) noexcept -> void {
        Reflect::ForEachFieldWithName(obj, [&](std::string_view, const auto& field) noexcept {
            using U = std::remove_cvref_t<decltype(field)>;
            if constexpr (std::same_as<U, bool>) {
                const uint32_t raw[4] {field ? 1u : 0u, 0u, 0u, 0u};
                packed[index] = packed[index].WithRaw(raw);
                ++index;
            } else if constexpr (std::same_as<U, int32_t>) {
                const uint32_t raw[4] {std::bit_cast<uint32_t>(field), 0u, 0u, 0u};
                packed[index] = packed[index].WithRaw(raw);
                ++index;
            } else if constexpr (std::same_as<U, uint32_t>) {
                const uint32_t raw[4] {field, 0u, 0u, 0u};
                packed[index] = packed[index].WithRaw(raw);
                ++index;
            } else if constexpr (std::is_enum_v<U>) {
                if constexpr (sizeof(std::underlying_type_t<U>) <= sizeof(uint32_t)) {
                    using Underlying = std::underlying_type_t<U>;
                    const uint32_t word = std::is_signed_v<Underlying>
                                              ? std::bit_cast<uint32_t>(static_cast<int32_t>(std::to_underlying(field)))
                                              : static_cast<uint32_t>(std::to_underlying(field));
                    const uint32_t raw[4] {word, 0u, 0u, 0u};
                    packed[index] = packed[index].WithRaw(raw);
                    ++index;
                }
            } else if constexpr (std::same_as<U, float>) {
                const uint32_t raw[4] {std::bit_cast<uint32_t>(field), 0u, 0u, 0u};
                packed[index] = packed[index].WithRaw(raw);
                ++index;
            } else if constexpr (std::same_as<U, FVec3>) {
                const uint32_t raw[4] {
                    std::bit_cast<uint32_t>(field.x), std::bit_cast<uint32_t>(field.y),
                    std::bit_cast<uint32_t>(field.z), 0u,
                };
                packed[index] = packed[index].WithRaw(raw);
                ++index;
            } else if constexpr (std::same_as<U, FVec4>) {
                const uint32_t raw[4] {
                    std::bit_cast<uint32_t>(field.x), std::bit_cast<uint32_t>(field.y),
                    std::bit_cast<uint32_t>(field.z), std::bit_cast<uint32_t>(field.w),
                };
                packed[index] = packed[index].WithRaw(raw);
                ++index;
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
        const uint64_t targetHash = entry.KeyHash();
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
                    if (!applied && schema.KeyHash() == targetHash &&
                        (entry.Key().size() == 0 || std::string_view(entry.Key()) == std::string_view(schema.Key()))) {
                        if constexpr (std::same_as<U, bool>) {
                            if (entry.Kind() == SettingKind::Bool) {
                                field   = (entry.Raw(0) != 0u);
                                applied = true;
                            }
                        } else if constexpr (std::same_as<U, int32_t>) {
                            if (entry.Kind() == SettingKind::Int32 || entry.Kind() == SettingKind::UInt32) {
                                field   = std::bit_cast<int32_t>(entry.Raw(0));
                                applied = true;
                            }
                        } else if constexpr (std::same_as<U, uint32_t>) {
                            if (entry.Kind() == SettingKind::UInt32 || entry.Kind() == SettingKind::Int32) {
                                field   = entry.Raw(0);
                                applied = true;
                            }
                        } else if constexpr (std::is_enum_v<U>) {
                            if (entry.Kind() == SettingKind::UInt32 || entry.Kind() == SettingKind::Int32) {
                                using Underlying = std::underlying_type_t<U>;
                                if constexpr (std::is_signed_v<Underlying>) {
                                    field = static_cast<U>(static_cast<Underlying>(std::bit_cast<int32_t>(entry.Raw(0))));
                                } else {
                                    field = static_cast<U>(static_cast<Underlying>(entry.Raw(0)));
                                }
                                applied = true;
                            }
                        } else if constexpr (std::same_as<U, float>) {
                            if (entry.Kind() == SettingKind::Float) {
                                field   = std::bit_cast<float>(entry.Raw(0));
                                applied = true;
                            }
                        } else if constexpr (std::same_as<U, FVec3>) {
                            if (entry.Kind() == SettingKind::Vec3) {
                                field.x = std::bit_cast<float>(entry.Raw(0));
                                field.y = std::bit_cast<float>(entry.Raw(1));
                                field.z = std::bit_cast<float>(entry.Raw(2));
                                applied = true;
                            }
                        } else if constexpr (std::same_as<U, FVec4>) {
                            if (entry.Kind() == SettingKind::Vec4) {
                                field.x = std::bit_cast<float>(entry.Raw(0));
                                field.y = std::bit_cast<float>(entry.Raw(1));
                                field.z = std::bit_cast<float>(entry.Raw(2));
                                field.w = std::bit_cast<float>(entry.Raw(3));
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
        if (kSchema[i].KeyHash() == keyHash) {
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
                    uint32_t raw[4] {};
                    if constexpr (std::same_as<U, bool>) {
                        raw[0] = field ? 1u : 0u;
                    } else if constexpr (std::same_as<U, int32_t>) {
                        raw[0] = std::bit_cast<uint32_t>(field);
                    } else if constexpr (std::same_as<U, uint32_t>) {
                        raw[0] = field;
                    } else if constexpr (std::is_enum_v<U>) {
                        using Underlying = std::underlying_type_t<U>;
                        if constexpr (std::is_signed_v<Underlying>) {
                            raw[0] = std::bit_cast<uint32_t>(static_cast<int32_t>(std::to_underlying(field)));
                        } else {
                            raw[0] = static_cast<uint32_t>(std::to_underlying(field));
                        }
                    } else if constexpr (std::same_as<U, float>) {
                        raw[0] = std::bit_cast<uint32_t>(field);
                    } else if constexpr (std::same_as<U, FVec3>) {
                        raw[0] = std::bit_cast<uint32_t>(field.x);
                        raw[1] = std::bit_cast<uint32_t>(field.y);
                        raw[2] = std::bit_cast<uint32_t>(field.z);
                    } else if constexpr (std::same_as<U, FVec4>) {
                        raw[0] = std::bit_cast<uint32_t>(field.x);
                        raw[1] = std::bit_cast<uint32_t>(field.y);
                        raw[2] = std::bit_cast<uint32_t>(field.z);
                        raw[3] = std::bit_cast<uint32_t>(field.w);
                    }
                    found = kSchema[targetIndex].WithRaw(raw);
                }
            } else if constexpr (std::is_class_v<U> && std::is_aggregate_v<U>) {
                self(self, field);
            }
        });
    };

    findWalk(findWalk, src);
    return found;
}

// --- Compile-time validated string-keyed settings API ------------------------
// Primary public surface for reading and patching pipeline settings via
// IGraphicsDevice::ApplySettings(entries...) and IGraphicsDevice::GetSetting<Field>().
// Every wrapper validates both its dotted key string and SettingKind against
// SliceSettingsSchema<GraphicsSettings>() at compile time.
namespace Render {

template <typename T>
[[nodiscard]] consteval auto KindFor() noexcept -> SettingKind {
    using U = std::remove_cvref_t<T>;
    if constexpr (std::same_as<U, bool>) {
        return SettingKind::Bool;
    } else if constexpr (std::same_as<U, int32_t>) {
        return SettingKind::Int32;
    } else if constexpr (std::same_as<U, uint32_t>) {
        return SettingKind::UInt32;
    } else if constexpr (std::is_enum_v<U>) {
        static_assert(sizeof(std::underlying_type_t<U>) <= sizeof(uint32_t), "Enum underlying type exceeds 32 bits");
        return std::is_signed_v<std::underlying_type_t<U>> ? SettingKind::Int32 : SettingKind::UInt32;
    } else if constexpr (std::same_as<U, float>) {
        return SettingKind::Float;
    } else if constexpr (std::same_as<U, FVec3>) {
        return SettingKind::Vec3;
    } else if constexpr (std::same_as<U, FVec4>) {
        return SettingKind::Vec4;
    } else {
        static_assert(!sizeof(U), "Unsupported SettingEntry type");
    }
}

[[nodiscard]] consteval auto SchemaHas(std::string_view key, SettingKind kind) noexcept -> bool {
    for (const auto& e : SliceSettingsSchema<GraphicsSettings>()) {
        if (std::string_view(e.Key()) == key) {
            const bool intCompat =
                (e.Kind() == SettingKind::Int32 || e.Kind() == SettingKind::UInt32) &&
                (kind == SettingKind::Int32 || kind == SettingKind::UInt32);
            return e.Kind() == kind || intCompat;
        }
    }
    return false;
}

template <typename T>
[[nodiscard]] constexpr auto PackValue(std::string_view key, const T& v) noexcept -> SettingEntry {
    uint32_t raw[4] {};
    using U = std::remove_cvref_t<T>;
    if constexpr (std::same_as<U, bool>) {
        raw[0] = v ? 1u : 0u;
    } else if constexpr (std::same_as<U, int32_t>) {
        raw[0] = std::bit_cast<uint32_t>(v);
    } else if constexpr (std::same_as<U, uint32_t>) {
        raw[0] = v;
    } else if constexpr (std::is_enum_v<U>) {
        using Underlying = std::underlying_type_t<U>;
        if constexpr (std::is_signed_v<Underlying>) {
            raw[0] = std::bit_cast<uint32_t>(static_cast<int32_t>(std::to_underlying(v)));
        } else {
            raw[0] = static_cast<uint32_t>(std::to_underlying(v));
        }
    } else if constexpr (std::same_as<U, float>) {
        raw[0] = std::bit_cast<uint32_t>(v);
    } else if constexpr (std::same_as<U, FVec3>) {
        raw[0] = std::bit_cast<uint32_t>(v.x);
        raw[1] = std::bit_cast<uint32_t>(v.y);
        raw[2] = std::bit_cast<uint32_t>(v.z);
    } else if constexpr (std::same_as<U, FVec4>) {
        raw[0] = std::bit_cast<uint32_t>(v.x);
        raw[1] = std::bit_cast<uint32_t>(v.y);
        raw[2] = std::bit_cast<uint32_t>(v.z);
        raw[3] = std::bit_cast<uint32_t>(v.w);
    }
    return SettingEntry::Make(key, KindFor<T>(), raw);
}

template <typename T>
[[nodiscard]] constexpr auto UnpackValue(const SettingEntry& entry) noexcept -> std::optional<T> {
    using U = std::remove_cvref_t<T>;
    if constexpr (std::same_as<U, bool>) {
        if (entry.Kind() != SettingKind::Bool) return std::nullopt;
        return entry.Raw(0) != 0u;
    } else if constexpr (std::same_as<U, int32_t>) {
        if (entry.Kind() != SettingKind::Int32 && entry.Kind() != SettingKind::UInt32) return std::nullopt;
        return std::bit_cast<int32_t>(entry.Raw(0));
    } else if constexpr (std::same_as<U, uint32_t>) {
        if (entry.Kind() != SettingKind::UInt32 && entry.Kind() != SettingKind::Int32) return std::nullopt;
        return entry.Raw(0);
    } else if constexpr (std::is_enum_v<U>) {
        if (entry.Kind() != SettingKind::UInt32 && entry.Kind() != SettingKind::Int32) return std::nullopt;
        using Underlying = std::underlying_type_t<U>;
        if constexpr (std::is_signed_v<Underlying>) {
            return static_cast<U>(static_cast<Underlying>(std::bit_cast<int32_t>(entry.Raw(0))));
        } else {
            return static_cast<U>(static_cast<Underlying>(entry.Raw(0)));
        }
    } else if constexpr (std::same_as<U, float>) {
        if (entry.Kind() != SettingKind::Float) return std::nullopt;
        return std::bit_cast<float>(entry.Raw(0));
    } else if constexpr (std::same_as<U, FVec3>) {
        if (entry.Kind() != SettingKind::Vec3) return std::nullopt;
        return FVec3 {
            std::bit_cast<float>(entry.Raw(0)),
            std::bit_cast<float>(entry.Raw(1)),
            std::bit_cast<float>(entry.Raw(2)),
        };
    } else if constexpr (std::same_as<U, FVec4>) {
        if (entry.Kind() != SettingKind::Vec4) return std::nullopt;
        return FVec4 {
            std::bit_cast<float>(entry.Raw(0)),
            std::bit_cast<float>(entry.Raw(1)),
            std::bit_cast<float>(entry.Raw(2)),
            std::bit_cast<float>(entry.Raw(3)),
        };
    } else {
        static_assert(!sizeof(U), "Unsupported SettingEntry type");
    }
}

template <StringLiteral Key, typename T>
struct SettingField {
    using ValueType = T;

    static constexpr std::string_view kKeyView = Key;
    static constexpr const char*      kKey     = Key.value.data();
    static_assert(SchemaHas(kKeyView, KindFor<T>()), "Unknown graphics setting key or mismatched type");

    T value {};

    [[nodiscard]] constexpr operator SettingEntry() const noexcept {
        return PackValue(kKeyView, value);
    }
};

template <typename T>
struct IsSettingFieldTrait : std::false_type {};

template <StringLiteral Key, typename T>
struct IsSettingFieldTrait<SettingField<Key, T>> : std::true_type {};

template <typename T>
concept IsSettingField = IsSettingFieldTrait<std::remove_cvref_t<T>>::value;

using QualityPreset = SettingField<"qualityPreset", QualityLevel>;

namespace Post {
    using Mode          = SettingField<"post.mode", int32_t>;
    using AoRadius      = SettingField<"post.aoRadius", float>;
    using AoBias        = SettingField<"post.aoBias", float>;
    using AoPower       = SettingField<"post.aoPower", float>;
    using GiIntensity   = SettingField<"post.giIntensity", float>;
    using GiSamples     = SettingField<"post.giSamples", int32_t>;
    using Vignette      = SettingField<"post.vignetteIntensity", float>;
    using VignettePower = SettingField<"post.vignettePower", float>;
    using GlowIntensity = SettingField<"post.glowIntensity", float>;
    using EnableSSR     = SettingField<"post.enableSSR", int32_t>;
    using Exposure      = SettingField<"post.exposure", float>;
    using BloomStrength = SettingField<"post.bloomStrength", float>;
    using Contrast      = SettingField<"post.contrast", float>;
    using Saturation    = SettingField<"post.saturation", float>;
    using Tonemapper    = SettingField<"post.tonemapper", int32_t>;
    using ColorFilter   = SettingField<"post.colorFilter", FVec3>;
    using RcasSharpness = SettingField<"post.rcasSharpness", float>;
} // namespace Post

namespace AA {
    using Mode           = SettingField<"antiAliasing.mode", AAMode>;
    using FxaaSubpix     = SettingField<"antiAliasing.fxaaSubpix", float>;
    using FxaaEdgeThresh = SettingField<"antiAliasing.fxaaEdgeThreshold", float>;
    using FxaaEdgeMin    = SettingField<"antiAliasing.fxaaEdgeThresholdMin", float>;
} // namespace AA

namespace Shadows {
    using Width      = SettingField<"shadows.width", float>;
    using Resolution = SettingField<"shadows.resolution", uint32_t>;
    using SunSize    = SettingField<"shadows.sunSize", float>;
} // namespace Shadows

namespace RT {
    using Reflections       = SettingField<"rayTracing.enableReflections", bool>;
    using Shadows           = SettingField<"rayTracing.enableShadows", bool>;
    using DiffuseGI         = SettingField<"rayTracing.enableDiffuseGI", bool>;
    using ReflectionSamples = SettingField<"rayTracing.reflectionSamples", uint32_t>;
    using ShadowSamples     = SettingField<"rayTracing.shadowSamples", uint32_t>;
    using DenoiserPasses    = SettingField<"rayTracing.denoiserPasses", uint32_t>;
    using MaxBounces        = SettingField<"rayTracing.maxBounces", uint32_t>;
    using RoughnessCutoff   = SettingField<"rayTracing.roughnessCutoff", float>;
    using AlphaTestingInBVH = SettingField<"rayTracing.alphaTestingInBVH", bool>;
} // namespace RT

namespace Env {
    using AmbientExposure = SettingField<"environment.ambientExposure", float>;
    using FullBright      = SettingField<"environment.fullBright", int32_t>;
    using UseLocalProbe   = SettingField<"environment.useLocalProbe", int32_t>;
    using ProbeMin        = SettingField<"environment.probeMin", FVec3>;
    using ProbeMax        = SettingField<"environment.probeMax", FVec3>;
    using ProbePos        = SettingField<"environment.probePos", FVec3>;
    using SkyZenith       = SettingField<"environment.skyZenith", FVec4>;
    using SkyHorizon      = SettingField<"environment.skyHorizon", FVec4>;
    using SkyGround       = SettingField<"environment.skyGround", FVec4>;
} // namespace Env

template <auto... Defaults>
    requires(sizeof...(Defaults) >= 1 && (std::convertible_to<decltype(Defaults), SettingEntry> && ...))
struct SettingGroup {
    static constexpr std::array<SettingEntry, sizeof...(Defaults)> kEntries {
        static_cast<SettingEntry>(Defaults)...
    };

    [[nodiscard]] constexpr operator std::span<const SettingEntry>() const noexcept {
        return kEntries;
    }
};

} // namespace Render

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
