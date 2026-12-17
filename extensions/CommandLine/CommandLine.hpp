// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// CommandLine/CommandLine.hpp
//
// Engine-independent command-line tokenizer, flag dispatcher, formatted
// `--help` / `--version` printer, environment loader (`CLI::LoadEnv`), and
// reflection-based struct binder (`CLI::Parser`). Links zero engine runtime
// symbols, allowing standalone CLI tools (`ztest`, test workers, offline
// utilities) and application hosts alike to expose reflected structs without
// pulling in `App` or `EngineConfig`.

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
#include <format>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <utility>
#include <vector>

namespace ZHLN::CLI {

enum class Error : uint8_t {
    InvalidValue    ZHLN_ANNOTATION(ZHLN::Description<"Invalid value"> {}) = 1,
    MissingValue    ZHLN_ANNOTATION(ZHLN::Description<"Missing value"> {}),
    UnknownArgument ZHLN_ANNOTATION(ZHLN::Description<"Unknown argument"> {}),
    DuplicateFlag   ZHLN_ANNOTATION(ZHLN::Description<"Duplicated flag"> {}),
};

// Why a tokenizer parse failed: the code, plus the one runtime datum only this
// library has -- which token. Static identity stays in the enum; the token is the
// subject. No out-parameters, and nothing here is prose.
struct Failure {
    Error       code {};
    std::string token {};

    // So `result.error() == CLI::Error::UnknownArgument` keeps reading the
    // way it always has: the question is about the verdict, not the token.
    friend constexpr auto operator==(const Failure& lhs, const Error rhs) noexcept -> bool {
        return lhs.code == rhs;
    }

    friend auto operator==(const Failure&, const Failure&) -> bool = default;
};

// This library links no engine symbols and needs no enum formatter to render
// its four verdicts. `DescribeError` is what a host's failure detail carries
// when it reports a rejected command line itself.
constexpr auto DescribeError(const Error code) noexcept -> std::string_view {
    switch (code) {
        case Error::InvalidValue:    return "invalid value";
        case Error::MissingValue:    return "missing value";
        case Error::UnknownArgument: return "unknown argument";
        case Error::DuplicateFlag:   return "duplicate flag";
    }
    return "rejected";
}

struct Token {
    std::string_view key;
    std::string_view value;
};

struct EnvDoc {
    std::string_view name;
    std::string_view value;
    std::string_view description;
};

struct FlagDoc {
    std::string_view key;
    std::string_view shortKey;
    std::string_view placeholder;
    std::string_view description;
};

struct Flag {
    std::string_view                                            key;
    std::string_view                                            shortKey;
    std::string_view                                            placeholder;
    std::string_view                                            description;
    std::function<std::expected<void, Error>(std::string_view)> action;
};

struct ParseConfig {
    std::string_view        programTitle     = "Zahlen Engine";
    std::string_view        usageSuffix      = "[options]";
    std::string_view        primaryHeading   = "Options";
    std::string_view        secondaryHeading = "Application Options";
    std::span<const EnvDoc> environmentDocs;
    bool                    addHelpFlag      = true;
    bool                    addVersionFlag   = true;
    bool                    printHelpOnError = true;
};

struct ParseResult {
    std::span<char* const> args;
    bool                   helpRequested    = false;
    bool                   versionRequested = false;
};

[[nodiscard]] auto Tokenize(std::span<char* const> args) -> std::vector<Token>;

[[nodiscard]] auto ExtractExecutableName(std::span<char* const> args, std::string_view fallback = "zahlen") -> std::string_view;

void PrintBuildVersion(std::string_view programTitle = "Zahlen Engine");

void PrintHelp(std::string_view exeName, std::span<const FlagDoc> primaryFlags, std::span<const FlagDoc> secondaryFlags, ParseConfig config);

// A rejected parse answers with `Failure`: the verdict and the token it is
// about. The parser prints the usage block on an unknown argument (guidance, not
// the error) but never an error line -- the caller holds the failure, so the caller
// prints it, once. A tool that simply prints what it got back gets the token too,
// which is the half a bare enum could never carry.
[[nodiscard]] auto Parse(std::span<char* const> args, std::span<const Flag> flags, const ParseConfig& config = {})
    -> std::expected<ParseResult, Failure>;

// --- Member annotations for `Parser::Bind` and `LoadEnv` ---------------------

template <auto Min, auto Max>
struct Range {
    static_assert(
        std::is_arithmetic_v<decltype(Min)> && std::is_arithmetic_v<decltype(Max)> &&
        !std::same_as<std::remove_cv_t<decltype(Min)>, bool> &&
        !std::same_as<std::remove_cv_t<decltype(Max)>, bool>,
        "CLI::Range bounds must be numeric (not bool)"
    );
    static_assert([] {
        if constexpr (std::integral<decltype(Min)> && std::integral<decltype(Max)> &&
                      !std::same_as<std::remove_cv_t<decltype(Min)>, bool> &&
                      !std::same_as<std::remove_cv_t<decltype(Max)>, bool>) {
            return std::cmp_less_equal(Min, Max);
        } else {
            return static_cast<long double>(Min) <= static_cast<long double>(Max);
        }
    }(), "CLI::Range minimum must not exceed maximum");
};

template <char Key>
struct Short {
    static_assert((Key >= 'a' && Key <= 'z') || (Key >= 'A' && Key <= 'Z'), "CLI::Short requires a letter");
};

// Seeds a config field from an environment variable via LoadEnv() (also called
// by Parser::Bind before CLI parsing, so CLI flags always win).
// Multiple Env annotations on one field apply in order (last set wins).
template <StringLiteral Var>
struct Env {
    static constexpr StringLiteral value = Var;
    static_assert(!std::string_view(Var).empty(), "CLI::Env variable name must not be empty");
};

// Inverts the boolean read from Env (e.g. `enableLegIK` paired with
// `CLI::Env<"ZHLN_DISABLE_IK">` and `CLI::Negated {}`).
struct Negated {};

// Opts a reflected enum field into kebab-case fallback and placeholder casing
// (default enum parsing stays exact-case).
struct KebabEnum {};

namespace TemplatedDetail {
template <typename T>
inline constexpr bool IsFixedString = false;
template <size_t N>
inline constexpr bool IsFixedString<FixedString<N>> = true;

template <typename T>
struct OptionalTraits {
    static constexpr bool kIsOptional = false;
    using ValueType                   = T;
};
template <typename T>
struct OptionalTraits<std::optional<T>> {
    static constexpr bool kIsOptional = true;
    using ValueType                   = T;
};

template <typename T>
struct VectorTraits {
    static constexpr bool kIsVector = false;
    using ValueType                 = T;
};
template <typename T>
struct VectorTraits<std::vector<T>> {
    static constexpr bool kIsVector = true;
    using ValueType                 = T;
};

template <typename T>
using UnwrapField = std::conditional_t<
    OptionalTraits<T>::kIsOptional,
    typename OptionalTraits<T>::ValueType,
    typename VectorTraits<T>::ValueType>;

template <typename Base>
inline constexpr bool IsNumeric = (std::integral<Base> && !std::same_as<Base, bool>) || std::floating_point<Base>;

template <typename Base>
inline constexpr bool IsSupported = std::same_as<Base, bool> || IsNumeric<Base> || std::same_as<Base, std::string> ||
                                    std::same_as<Base, std::filesystem::path> || IsFixedString<Base> || std::is_enum_v<Base>;

template <typename Field>
inline constexpr bool IsRepeatableField =
    VectorTraits<Field>::kIsVector && IsSupported<typename VectorTraits<Field>::ValueType> &&
    !std::same_as<typename VectorTraits<Field>::ValueType, bool>;

template <typename T>
struct EnvAnnotation {
    static constexpr bool kIsEnv = false;
};
template <StringLiteral Var>
struct EnvAnnotation<Env<Var>> {
    static constexpr bool             kIsEnv = true;
    static constexpr std::string_view kValue = Env<Var>::value;
};

template <auto Member>
consteval auto EnvCount() -> std::size_t {
    std::size_t count = 0;
    Reflect::ForEachAnnotationType<Member>([&]<typename Ann>() {
        if constexpr (EnvAnnotation<Ann>::kIsEnv) ++count;
    });
    return count;
}

template <auto Member, std::size_t Count>
consteval auto ExtractEnvs() -> std::array<std::string_view, Count> {
    std::array<std::string_view, Count> result {};
    std::size_t                         index = 0;
    Reflect::ForEachAnnotationType<Member>([&]<typename Ann>() {
        if constexpr (EnvAnnotation<Ann>::kIsEnv) result[index++] = EnvAnnotation<Ann>::kValue;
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
[[nodiscard]] auto ParseValue(std::string_view value, bool allowEmptyBool) -> std::expected<BaseField, Error> {
    BaseField parsed {};
    if constexpr (std::same_as<BaseField, bool>) {
        if ((allowEmptyBool && value.empty()) || value == "on" || value == "true" || value == "1" || value == "yes") parsed = true;
        else if (value == "off" || value == "false" || value == "0" || value == "no") parsed = false;
        else return std::unexpected(Error::InvalidValue);
    } else {
        if (value.empty()) return std::unexpected(Error::MissingValue);
        if constexpr (std::integral<BaseField>) {
            const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), parsed);
            if (error != std::errc {} || end != value.data() + value.size()) return std::unexpected(Error::InvalidValue);
        } else if constexpr (std::floating_point<BaseField>) {
            const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), parsed, std::chars_format::general);
            if (error != std::errc {} || end != value.data() + value.size() || !std::isfinite(parsed))
                return std::unexpected(Error::InvalidValue);
        } else if constexpr (std::same_as<BaseField, std::string>) {
            parsed.assign(value);
        } else if constexpr (std::same_as<BaseField, std::filesystem::path>) {
            parsed = std::filesystem::path(value);
        } else if constexpr (IsFixedString<BaseField>) {
            if (value.size() > BaseField::kMaxTextLength) return std::unexpected(Error::InvalidValue);
            parsed.assign(value); // never silently truncate names or paths
        } else if constexpr (std::is_enum_v<BaseField>) {
            auto selected = Reflect::StringToEnum<BaseField>(value);
            if constexpr (Reflect::HasAnnotation<KebabEnum, Member>()) {
                if (!selected) {
                    for (const auto& entry: Reflect::kEnumEntries<BaseField>) {
                        if (KebabCase(entry.name) == value) {
                            selected = entry.value;
                            break;
                        }
                    }
                }
            }
            if (!selected) return std::unexpected(Error::InvalidValue);
            parsed = *selected;
        }
    }
    if constexpr (IsNumeric<BaseField> && Reflect::AnnotationCountOf<Range, Member>() > 0) {
        constexpr long double min    = Reflect::AnnotationTemplateArgument<Range, Member, 0, long double>();
        constexpr long double max    = Reflect::AnnotationTemplateArgument<Range, Member, 1, long double>();
        const long double     number = static_cast<long double>(parsed);
        if (number < min || number > max) return std::unexpected(Error::InvalidValue);
    }
    return parsed;
}

template <typename T>
inline constexpr bool UnsupportedField = false;
} // namespace TemplatedDetail

// Populates fields annotated with Env<...> (recursing into nested aggregates)
// without registering any CLI flags. Empty or invalid values are ignored so
// malformed environment settings keep their field defaults.
template <typename T>
    requires(!std::is_const_v<T> && std::is_class_v<T>)
void LoadEnv(T& target) {
    Reflect::ForEachDataMember<T>([&]<auto member>() {
        using Field     = std::remove_cvref_t<decltype(Reflect::MemberValue<member>(target))>;
        using BaseField = TemplatedDetail::UnwrapField<Field>;
        if constexpr (!TemplatedDetail::VectorTraits<Field>::kIsVector && TemplatedDetail::IsSupported<BaseField>) {
            constexpr size_t envCount   = TemplatedDetail::EnvCount<member>();
            constexpr bool   negatedEnv = Reflect::HasAnnotation<Negated, member>();
            static_assert(!negatedEnv || (std::same_as<BaseField, bool> && envCount > 0), "CLI::Negated requires a bool field with CLI::Env");
            static_assert(!Reflect::HasAnnotation<KebabEnum, member>() || std::is_enum_v<BaseField>, "CLI::KebabEnum applies only to enum fields");
            if constexpr (envCount > 0) {
                auto&          field   = Reflect::MemberValue<member>(target);
                constexpr auto envVars = TemplatedDetail::ExtractEnvs<member, envCount>();
                for (const std::string_view envName: envVars) {
                    const std::string envKey(envName);
                    const char*       raw = std::getenv(envKey.c_str());
                    if (raw == nullptr || raw[0] == '\0') continue;
                    if constexpr (std::same_as<BaseField, bool>) {
                        if (const auto parsed = TemplatedDetail::ParseBoolEnvValue(raw)) {
                            field = negatedEnv ? !*parsed : *parsed;
                        }
                    } else if (auto parsed = TemplatedDetail::ParseValue<member, BaseField>(std::string_view(raw), false)) {
                        field = std::move(*parsed);
                    }
                }
            }
        } else if constexpr (TemplatedDetail::IsRepeatableField<Field>) {
            static_assert(TemplatedDetail::EnvCount<member>() == 0, "CLI::Env is not supported on repeatable vector fields");
            static_assert(!Reflect::HasAnnotation<Negated, member>(), "CLI::Negated requires a bool field with CLI::Env");
            static_assert(!Reflect::HasAnnotation<KebabEnum, member>() || std::is_enum_v<BaseField>, "CLI::KebabEnum applies only to enum fields");
        } else if constexpr (std::is_aggregate_v<Field> && std::is_class_v<Field> && !std::same_as<Field, std::span<const uint8_t>>) {
            LoadEnv(Reflect::MemberValue<member>(target));
        }
    });
}

// A copyable, owned flag schema. Only actions borrow the objects bound by
// Bind; the generated keys, aliases and enum choices survive copies.
class Parser {
  public:
    auto Add(Flag flag) -> Parser& {
        for (const Flag& existing: _flags) {
            if (existing.key == flag.key || (!flag.shortKey.empty() && (existing.key == flag.shortKey || existing.shortKey == flag.shortKey)) ||
                (!existing.shortKey.empty() && existing.shortKey == flag.key)) {
                _duplicate = true;
            }
        }
        _flags.push_back(std::move(flag));
        return *this;
    }

    auto Extend(std::span<const Flag> flags) -> Parser& {
        for (const Flag& flag: flags) Add(flag);
        return *this;
    }

    [[nodiscard]] auto Flags() const noexcept -> std::span<const Flag> { return _flags; }

    // The failure is a value: the verdict and the token it is about. The caller
    // prints it, once, wherever its own error line lives.
    [[nodiscard]] auto Parse(std::span<char* const> args, const ParseConfig& options = {}) const
        -> std::expected<ParseResult, Failure> {
        if (_duplicate) {
            return std::unexpected(Failure {.code = Error::DuplicateFlag, .token = {}});
        }
        return CLI::Parse(args, _flags, options);
    }

    // Ordinary scalar fields, std::optional<T>, and repeatable std::vector<T>
    // (non-bool) bind automatically; nested aggregates use a kebab-case prefix
    // (physics.maxBodies -> --physics-max-bodies). Environment defaults are
    // loaded first so explicit CLI flags always win.
    template <typename T>
        requires(!std::is_const_v<T> && std::is_class_v<T>)
    auto Bind(T& target) -> Parser& {
        LoadEnv(target);
        BindMembers(target, "--");
        return *this;
    }

  private:
    template <typename T>
    void BindMembers(T& target, std::string prefix) {
        Reflect::ForEachDataMember<T>([&]<auto member>() {
            using Field                     = std::remove_cvref_t<decltype(Reflect::MemberValue<member>(target))>;
            using BaseField                 = TemplatedDetail::UnwrapField<Field>;
            constexpr bool isVector         = TemplatedDetail::IsRepeatableField<Field>;
            constexpr bool isSingle         = !TemplatedDetail::VectorTraits<Field>::kIsVector && TemplatedDetail::IsSupported<BaseField>;
            constexpr std::string_view name = Reflect::MemberName<member>();
            static_assert(!name.empty(), "Reflected CLI fields must be named");
            if constexpr (isSingle || isVector) {
                constexpr size_t rangeCount = Reflect::AnnotationCountOf<Range, member>();
                static_assert(rangeCount <= 1, "Only one CLI::Range annotation is allowed per field");
                static_assert(rangeCount == 0 || TemplatedDetail::IsNumeric<BaseField>, "CLI::Range applies only to numeric config fields");
                static_assert(Reflect::AnnotationCountOf<Short, member>() <= 1, "Only one CLI::Short annotation is allowed per field");
                constexpr std::string_view description = Reflect::GetDescriptionText<member>();
                auto key = std::make_shared<const std::string>(prefix + TemplatedDetail::KebabCase(name));
                std::shared_ptr<const std::string> shortKey;
                if constexpr (Reflect::AnnotationCountOf<Short, member>() > 0) {
                    constexpr char letter = Reflect::AnnotationTemplateArgument<Short, member, 0, char>();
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
                } else if constexpr (std::same_as<BaseField, std::string> || TemplatedDetail::IsFixedString<BaseField>) {
                    placeholder = "<text>";
                } else if constexpr (std::is_enum_v<BaseField>) {
                    constexpr auto names = Reflect::EnumNames<BaseField>();
                    static_assert(!names.empty(), "A reflected CLI enum must have at least one enumerator");
                    std::string choices = "<";
                    for (std::string_view choice: names) {
                        if (choices.size() > 1) choices.push_back('|');
                        if constexpr (Reflect::HasAnnotation<KebabEnum, member>()) {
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
                Add(Flag {
                    .key         = *key,
                    .shortKey    = shortKey ? std::string_view(*shortKey) : std::string_view {},
                    .placeholder = placeholder,
                    .description = description.empty() ? std::string_view(*key).substr(2) : description,
                    .action      = [field](std::string_view value) -> std::expected<void, Error> {
                        auto parsed = TemplatedDetail::ParseValue<member, BaseField>(value, !isVector);
                        if (!parsed) return std::unexpected(parsed.error());
                        if constexpr (isVector) {
                            field->push_back(std::move(*parsed));
                        } else {
                            *field = std::move(*parsed); // commit only after validation
                        }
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
                BindMembers(Reflect::MemberValue<member>(target), prefix + TemplatedDetail::KebabCase(name) + "-");
            } else {
                static_assert(
                    TemplatedDetail::UnsupportedField<Field>,
                    "CLI field needs a scalar, reflected enum, std::optional, repeatable std::vector, or nested aggregate"
                );
            }
        });
    }

    std::vector<Flag>                               _flags;
    std::vector<std::shared_ptr<const std::string>> _ownedText;
    bool                                            _duplicate = false;
};

} // namespace ZHLN::CLI

// "unknown argument ('--cubes')": the verdict in words, then the token when there
// is one. No reflection, so this stays in a library that links no engine symbols.
template <>
struct std::formatter<ZHLN::CLI::Failure, char>: std::formatter<std::string, char> {
    template <typename Context>
    auto format(const ZHLN::CLI::Failure& failure, Context& ctx) const {
        std::string text(ZHLN::CLI::DescribeError(failure.code));
        if (!failure.token.empty()) {
            text += " ('";
            text += failure.token;
            text += "')";
        }
        return std::formatter<std::string, char>::format(text, ctx);
    }
};
