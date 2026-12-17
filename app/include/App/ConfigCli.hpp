// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Host-owned reflection binding. The tokenizer in zahlen_command_line knows
// nothing about the engine; only this application/host-runner layer selects
// EngineConfig as a schema and handles process commands.
#include <CommandLine/CommandLine.hpp>
#include <Zahlen/Config.hpp>
#include <Zahlen/Core/Description.hpp>
#include <Zahlen/Core/Reflection/Annotations.hpp>
#include <Zahlen/Core/Reflection/Enums.hpp>
#include <Zahlen/Core/Reflection/Structs.hpp>
#include <Zahlen/Core/String.hpp>
#include <array>
#include <charconv>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <utility>
#include <vector>

namespace ZHLN {

// Optional member annotations shared by EngineConfig and game launch configs.
template <auto Min, auto Max>
struct CliRange {
    static_assert(
        std::is_arithmetic_v<decltype(Min)> && std::is_arithmetic_v<decltype(Max)> &&
        !std::same_as<std::remove_cv_t<decltype(Min)>, bool> &&
        !std::same_as<std::remove_cv_t<decltype(Max)>, bool>,
        "CliRange bounds must be numeric (not bool)"
    );
    static_assert([] {
        if constexpr (std::integral<decltype(Min)> && std::integral<decltype(Max)> &&
                      !std::same_as<std::remove_cv_t<decltype(Min)>, bool> &&
                      !std::same_as<std::remove_cv_t<decltype(Max)>, bool>) {
            return std::cmp_less_equal(Min, Max);
        } else {
            return static_cast<long double>(Min) <= static_cast<long double>(Max);
        }
    }(), "CliRange minimum must not exceed maximum");
};

template <char Key>
struct CliShort {
    static_assert((Key >= 'a' && Key <= 'z') || (Key >= 'A' && Key <= 'Z'), "CliShort requires a letter");
};

// Seeds a config field from an environment variable via LoadEnv() (also called
// by ConfigCli::WithConfig before CLI parsing, so CLI flags always win).
// Multiple CliEnv annotations on one field apply in order (last set wins).
template <StringLiteral Var>
struct CliEnv {
    static constexpr StringLiteral value = Var;
    static_assert(!std::string_view(Var).empty(), "CliEnv variable name must not be empty");
};

// Inverts the boolean read from CliEnv (e.g. `enableLegIK` paired with
// `CliEnv<"ZHLN_DISABLE_IK">` and `CliEnvNegated {}`).
struct CliEnvNegated {};

// Opts a reflected enum field into kebab-case fallback and placeholder casing
// (default enum parsing stays exact-case).
struct CliKebabEnum {};

namespace TemplatedDetail {
template <typename T>
inline constexpr bool IsCliFixedString = false;
template <size_t N>
inline constexpr bool IsCliFixedString<FixedString<N>> = true;

template <typename T>
struct CliOptionalTraits {
    static constexpr bool kIsOptional = false;
    using ValueType                   = T;
};
template <typename T>
struct CliOptionalTraits<std::optional<T>> {
    static constexpr bool kIsOptional = true;
    using ValueType                   = T;
};
template <typename T>
using UnwrapCliOptional = typename CliOptionalTraits<T>::ValueType;

template <typename Base>
inline constexpr bool IsCliNumeric = (std::integral<Base> && !std::same_as<Base, bool>) || std::floating_point<Base>;

template <typename Base>
inline constexpr bool IsCliSupported = std::same_as<Base, bool> || IsCliNumeric<Base> || std::same_as<Base, std::string> ||
                                       std::same_as<Base, std::filesystem::path> || IsCliFixedString<Base> || std::is_enum_v<Base>;

template <typename T>
struct CliEnvAnnotation {
    static constexpr bool kIsEnv = false;
};
template <StringLiteral Var>
struct CliEnvAnnotation<CliEnv<Var>> {
    static constexpr bool             kIsEnv = true;
    static constexpr std::string_view kValue = CliEnv<Var>::value;
};

template <auto Member>
consteval auto CliEnvCount() -> std::size_t {
    std::size_t count = 0;
    Reflect::ForEachAnnotationType<Member>([&]<typename Ann>() {
        if constexpr (CliEnvAnnotation<Ann>::kIsEnv) ++count;
    });
    return count;
}

template <auto Member, std::size_t Count>
consteval auto ExtractCliEnvs() -> std::array<std::string_view, Count> {
    std::array<std::string_view, Count> result {};
    std::size_t                         index = 0;
    Reflect::ForEachAnnotationType<Member>([&]<typename Ann>() {
        if constexpr (CliEnvAnnotation<Ann>::kIsEnv) result[index++] = CliEnvAnnotation<Ann>::kValue;
    });
    return result;
}

inline auto KebabCase(std::string_view name) -> std::string {
    std::string key;
    for (size_t i = 0; i < name.size(); ++i) {
        const char c = name[i];
        if (c == '_') {
            if (key.empty() || key.back() != '-') key.push_back('-');
        } else if (c >= 'A' && c <= 'Z') {
            const char prev     = i > 0 ? name[i - 1] : '\0';
            const char next     = i + 1 < name.size() ? name[i + 1] : '\0';
            const bool boundary = (prev >= 'a' && prev <= 'z') || (prev >= '0' && prev <= '9') ||
                                  (prev >= 'A' && prev <= 'Z' && next >= 'a' && next <= 'z');
            if (boundary && !key.empty() && key.back() != '-') key.push_back('-');
            key.push_back(static_cast<char>(c - 'A' + 'a'));
        } else {
            key.push_back(c);
        }
    }
    return key;
}

[[nodiscard]] inline auto ParseBoolEnvValue(std::string_view value) noexcept -> std::optional<bool> {
    if (value == "on" || value == "ON" || value == "true" || value == "TRUE" || value == "1" || value == "yes" || value == "YES") return true;
    if (value == "off" || value == "OFF" || value == "false" || value == "FALSE" || value == "0" || value == "no" || value == "NO") return false;
    return std::nullopt;
}

template <auto Member, typename BaseField>
[[nodiscard]] auto ParseCliValue(std::string_view value, bool allowEmptyBool) -> std::expected<BaseField, CommandLineError> {
    BaseField parsed {};
    if constexpr (std::same_as<BaseField, bool>) {
        if ((allowEmptyBool && value.empty()) || value == "on" || value == "true" || value == "1" || value == "yes") parsed = true;
        else if (value == "off" || value == "false" || value == "0" || value == "no") parsed = false;
        else return std::unexpected(CommandLineError::InvalidValue);
    } else {
        if (value.empty()) return std::unexpected(CommandLineError::MissingValue);
        if constexpr (std::integral<BaseField>) {
            const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), parsed);
            if (error != std::errc {} || end != value.data() + value.size()) return std::unexpected(CommandLineError::InvalidValue);
        } else if constexpr (std::floating_point<BaseField>) {
            const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), parsed, std::chars_format::general);
            if (error != std::errc {} || end != value.data() + value.size() || !std::isfinite(parsed))
                return std::unexpected(CommandLineError::InvalidValue);
        } else if constexpr (std::same_as<BaseField, std::string>) {
            parsed.assign(value);
        } else if constexpr (std::same_as<BaseField, std::filesystem::path>) {
            parsed = std::filesystem::path(value);
        } else if constexpr (IsCliFixedString<BaseField>) {
            if (value.size() > BaseField::kMaxTextLength) return std::unexpected(CommandLineError::InvalidValue);
            parsed.assign(value); // never silently truncate names or paths
        } else if constexpr (std::is_enum_v<BaseField>) {
            auto selected = Reflect::StringToEnum<BaseField>(value);
            if constexpr (Reflect::HasAnnotation<CliKebabEnum, Member>()) {
                if (!selected) {
                    for (const auto& entry: Reflect::kEnumEntries<BaseField>) {
                        if (KebabCase(entry.name) == value) {
                            selected = entry.value;
                            break;
                        }
                    }
                }
            }
            if (!selected) return std::unexpected(CommandLineError::InvalidValue);
            parsed = *selected;
        }
    }
    if constexpr (IsCliNumeric<BaseField> && Reflect::AnnotationCountOf<CliRange, Member>() > 0) {
        constexpr long double min    = Reflect::AnnotationTemplateArgument<CliRange, Member, 0, long double>();
        constexpr long double max    = Reflect::AnnotationTemplateArgument<CliRange, Member, 1, long double>();
        const long double     number = static_cast<long double>(parsed);
        if (number < min || number > max) return std::unexpected(CommandLineError::InvalidValue);
    }
    return parsed;
}

template <typename T>
inline constexpr bool UnsupportedCliField = false;
} // namespace TemplatedDetail

// Populates fields annotated with CliEnv<...> (recursing into nested
// aggregates) without registering any CLI flags. Empty or invalid values are
// ignored so malformed environment settings keep their field defaults.
template <typename T>
    requires(!std::is_const_v<T> && std::is_class_v<T>)
void LoadEnv(T& target) {
    Reflect::ForEachDataMember<T>([&]<auto member>() {
        using Field     = std::remove_cvref_t<decltype(Reflect::MemberValue<member>(target))>;
        using BaseField = TemplatedDetail::UnwrapCliOptional<Field>;
        if constexpr (TemplatedDetail::IsCliSupported<BaseField>) {
            constexpr size_t envCount   = TemplatedDetail::CliEnvCount<member>();
            constexpr bool   negatedEnv = Reflect::HasAnnotation<CliEnvNegated, member>();
            static_assert(!negatedEnv || (std::same_as<BaseField, bool> && envCount > 0), "CliEnvNegated requires a bool field with CliEnv");
            static_assert(!Reflect::HasAnnotation<CliKebabEnum, member>() || std::is_enum_v<BaseField>, "CliKebabEnum applies only to enum fields");
            if constexpr (envCount > 0) {
                auto&          field   = Reflect::MemberValue<member>(target);
                constexpr auto envVars = TemplatedDetail::ExtractCliEnvs<member, envCount>();
                for (const std::string_view envName: envVars) {
                    const std::string envKey(envName);
                    const char*       raw = std::getenv(envKey.c_str());
                    if (raw == nullptr || raw[0] == '\0') continue;
                    if constexpr (std::same_as<BaseField, bool>) {
                        if (const auto parsed = TemplatedDetail::ParseBoolEnvValue(raw)) {
                            field = negatedEnv ? !*parsed : *parsed;
                        }
                    } else if (auto parsed = TemplatedDetail::ParseCliValue<member, BaseField>(std::string_view(raw), false)) {
                        field = std::move(*parsed);
                    }
                }
            }
        } else if constexpr (std::is_aggregate_v<Field> && std::is_class_v<Field> && !std::same_as<Field, std::span<const uint8_t>>) {
            LoadEnv(Reflect::MemberValue<member>(target));
        }
    });
}

// A copyable, owned flag schema. Only actions borrow the objects bound by
// WithConfig; the generated keys, aliases and enum choices survive copies.
class ConfigCli {
  public:
    auto Add(CliFlag flag) -> ConfigCli& {
        for (const CliFlag& existing: _flags) {
            if (existing.key == flag.key || (!flag.shortKey.empty() && (existing.key == flag.shortKey || existing.shortKey == flag.shortKey)) ||
                (!existing.shortKey.empty() && existing.shortKey == flag.key)) {
                _duplicate = true;
            }
        }
        _flags.push_back(std::move(flag));
        return *this;
    }

    auto Extend(std::span<const CliFlag> flags) -> ConfigCli& {
        for (const CliFlag& flag: flags) Add(flag);
        return *this;
    }

    [[nodiscard]] auto Flags() const noexcept -> std::span<const CliFlag> { return _flags; }
    // The failure is a value: the verdict and the token it is about. The caller
    // prints it, once, wherever its own error line lives.
    [[nodiscard]] auto Parse(std::span<char* const> args, const CliParseConfig& options = {}) const
        -> std::expected<CliParseResult, CliFailure> {
        if (_duplicate) {
            return std::unexpected(CliFailure {.code = CommandLineError::DuplicateFlag, .token = {}});
        }
        return ParseCli(args, _flags, options);
    }

    // Ordinary scalar fields bind automatically; nested aggregates use a
    // kebab-case prefix (physics.maxBodies -> --physics-max-bodies). The sole
    // programmatic-only EngineConfig field is its non-owning pipeline byte span.
    template <typename T>
        requires(!std::is_const_v<T> && std::is_class_v<T>)
    auto WithConfig(T& target) -> ConfigCli& {
        LoadEnv(target);
        Bind(target, "--");
        return *this;
    }

  private:
    template <typename T>
    void Bind(T& target, std::string prefix) {
        Reflect::ForEachDataMember<T>([&]<auto member>() {
            using Field                     = std::remove_cvref_t<decltype(Reflect::MemberValue<member>(target))>;
            using BaseField                 = TemplatedDetail::UnwrapCliOptional<Field>;
            constexpr std::string_view name = Reflect::MemberName<member>();
            static_assert(!name.empty(), "Reflected CLI fields must be named");
            if constexpr (TemplatedDetail::IsCliSupported<BaseField>) {
                constexpr size_t rangeCount = Reflect::AnnotationCountOf<CliRange, member>();
                static_assert(rangeCount <= 1, "Only one CliRange annotation is allowed per field");
                static_assert(rangeCount == 0 || TemplatedDetail::IsCliNumeric<BaseField>, "CliRange applies only to numeric config fields");
                static_assert(Reflect::AnnotationCountOf<CliShort, member>() <= 1, "Only one CliShort annotation is allowed per field");
                constexpr std::string_view description = Reflect::GetDescriptionText<member>();
                auto key = std::make_shared<const std::string>(prefix + TemplatedDetail::KebabCase(name));
                std::shared_ptr<const std::string> shortKey;
                if constexpr (Reflect::AnnotationCountOf<CliShort, member>() > 0) {
                    constexpr char letter = Reflect::AnnotationTemplateArgument<CliShort, member, 0, char>();
                    shortKey = std::make_shared<const std::string>(std::string("-") + letter);
                }
                std::string_view placeholder;
                std::shared_ptr<const std::string> enumChoices;
                if constexpr (std::same_as<BaseField, bool>) {
                    placeholder = "[on|off|true|false]";
                } else if constexpr (std::integral<BaseField>) {
                    placeholder = "<integer>";
                } else if constexpr (std::floating_point<BaseField>) {
                    placeholder = "<number>";
                } else if constexpr (std::same_as<BaseField, std::filesystem::path>) {
                    placeholder = "<path>";
                } else if constexpr (std::same_as<BaseField, std::string> || TemplatedDetail::IsCliFixedString<BaseField>) {
                    placeholder = "<text>";
                } else if constexpr (std::is_enum_v<BaseField>) {
                    constexpr auto names = Reflect::EnumNames<BaseField>();
                    static_assert(!names.empty(), "A reflected CLI enum must have at least one enumerator");
                    std::string choices = "<";
                    for (std::string_view choice: names) {
                        if (choices.size() > 1) choices.push_back('|');
                        if constexpr (Reflect::HasAnnotation<CliKebabEnum, member>()) {
                            choices.append(TemplatedDetail::KebabCase(choice));
                        } else {
                            choices.append(choice);
                        }
                    }
                    choices.push_back('>');
                    enumChoices = std::make_shared<const std::string>(std::move(choices));
                    placeholder = *enumChoices;
                }
                auto* field = &Reflect::MemberValue<member>(target);
                Add(CliFlag {
                    .key         = *key,
                    .shortKey    = shortKey ? std::string_view(*shortKey) : std::string_view {},
                    .placeholder = placeholder,
                    .description = description.empty() ? std::string_view(*key).substr(2) : description,
                    .action      = [field](std::string_view value) -> std::expected<void, CommandLineError> {
                        auto parsed = TemplatedDetail::ParseCliValue<member, BaseField>(value, true);
                        if (!parsed) return std::unexpected(parsed.error());
                        *field = std::move(*parsed); // commit only after validation
                        return {};
                    },
                });
                _ownedText.push_back(std::move(key));
                if (shortKey) _ownedText.push_back(std::move(shortKey));
                if (enumChoices) _ownedText.push_back(std::move(enumChoices));
            } else if constexpr (std::same_as<Field, std::span<const uint8_t>>) {
                // Binary data has no textual CLI representation; use C++ config.
            } else if constexpr (std::is_pointer_v<Field>) {
                // Callback handles and opaque pointers have no textual CLI
                // representation; use C++ config.
            } else if constexpr (std::is_aggregate_v<Field> && std::is_class_v<Field>) {
                Bind(Reflect::MemberValue<member>(target), prefix + TemplatedDetail::KebabCase(name) + "-");
            } else {
                static_assert(TemplatedDetail::UnsupportedCliField<Field>, "CLI field needs a scalar, reflected enum or nested aggregate");
            }
        });
    }

    std::vector<CliFlag> _flags;
    std::vector<std::shared_ptr<const std::string>> _ownedText;
    bool _duplicate = false;
};

struct EngineCliResult {
    bool helpRequested = false;
    bool versionRequested = false;
    bool graphRequested = false;
};

// One host-side binding for apps, Kernel tools and bespoke samples. Extra
// flags are game-specific; duplicate keys (including reflected keys) fail.
// A rejected command line comes back typed: CliFailure names the verdict and the
// token, and the parser prints no error line of its own -- so a host that reports
// through AppFailure and App::ExitStatus says it once, in full.
[[nodiscard]] auto ParseEngineConfig(
    std::span<char* const> args, EngineConfig& config, std::span<const CliFlag> extraFlags = {},
    CliParseConfig parseConfig = {}
) -> std::expected<EngineCliResult, CliFailure>;

} // namespace ZHLN
