// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// CommandLine/CommandLine.hpp
//
// Generic, engine-independent command-line tokenizer, flag dispatcher, and
// formatted `--help` / `--version` printer. Links zero engine runtime symbols,
// allowing CLI tools (`ztest`, test workers, offline utilities) to expose only
// their own flags while host layers bind their own configuration through reflection.

#include <Zahlen/Core/Description.hpp>
#include <cstdint>
#include <expected>
#include <functional>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ZHLN {

enum class CommandLineError : uint8_t {
    InvalidValue    ZHLN_ANNOTATION(ZHLN::Description<"Invalid value"> {}) = 1,
    MissingValue    ZHLN_ANNOTATION(ZHLN::Description<"Missing value"> {}),
    UnknownArgument ZHLN_ANNOTATION(ZHLN::Description<"Unknown argument"> {}),
    DuplicateFlag   ZHLN_ANNOTATION(ZHLN::Description<"Duplicated flag"> {}),
};

// Why a tokenizer parse failed: the code, plus the one runtime datum only this
// library has -- which token. Static identity stays in the enum; the token is the
// subject. No out-parameters, and nothing here is prose.
struct CliFailure {
    CommandLineError code {};
    std::string      token {};

    // So `result.error() == CommandLineError::UnknownArgument` keeps reading the
    // way it always has: the question is about the verdict, not the token.
    friend constexpr auto operator==(const CliFailure& lhs, const CommandLineError rhs) noexcept -> bool {
        return lhs.code == rhs;
    }

    friend auto operator==(const CliFailure&, const CliFailure&) -> bool = default;
};

// This library links no engine symbols and has no enum formatter, so its four
// verdicts are spelled here, in text. `Describe` is what a host's failure detail
// carries when it reports a rejected command line itself.
constexpr auto DescribeCommandLineError(const CommandLineError code) noexcept -> std::string_view {
    switch (code) {
        case CommandLineError::InvalidValue:    return "invalid value";
        case CommandLineError::MissingValue:    return "missing value";
        case CommandLineError::UnknownArgument: return "unknown argument";
        case CommandLineError::DuplicateFlag:   return "duplicate flag";
    }
    return "rejected";
}

struct CliToken {
    std::string_view key;
    std::string_view value;
};

struct CliEnvDoc {
    std::string_view name;
    std::string_view value;
    std::string_view description;
};

namespace CLI {

struct FlagDoc {
    std::string_view key;
    std::string_view shortKey;
    std::string_view placeholder;
    std::string_view description;
};

} // namespace CLI

struct CliFlag {
    std::string_view                                                       key;
    std::string_view                                                       shortKey;
    std::string_view                                                       placeholder;
    std::string_view                                                       description;
    std::function<std::expected<void, CommandLineError>(std::string_view)> action;
};

struct CliParseConfig {
    std::string_view           programTitle     = "Zahlen Engine";
    std::string_view           usageSuffix      = "[options]";
    std::string_view           primaryHeading   = "Options";
    std::string_view           secondaryHeading = "Application Options";
    std::span<const CliEnvDoc> environmentDocs;
    bool                       addHelpFlag      = true;
    bool                       addVersionFlag   = true;
    bool                       printHelpOnError = true;
};

struct CliParseResult {
    std::span<char* const> args;
    bool                   helpRequested    = false;
    bool                   versionRequested = false;
};

[[nodiscard]] auto TokenizeCliArgs(std::span<char* const> args) -> std::vector<CliToken>;

[[nodiscard]] auto ExtractExecutableName(std::span<char* const> args, std::string_view fallback = "zahlen") -> std::string_view;

void PrintBuildVersion(std::string_view programTitle = "Zahlen Engine");

void PrintCliHelp(std::string_view exeName, std::span<const CLI::FlagDoc> primaryFlags, std::span<const CLI::FlagDoc> secondaryFlags, CliParseConfig config);

// A rejected parse answers with `CliFailure`: the verdict and the token it is
// about. The parser prints the usage block on an unknown argument (guidance, not
// the error) but never an error line -- the caller holds the failure, so the caller
// prints it, once. A tool that simply prints what it got back gets the token too,
// which is the half a bare enum could never carry.
[[nodiscard]] auto ParseCli(std::span<char* const> args, std::span<const CliFlag> flags, const CliParseConfig& config = {})
    -> std::expected<CliParseResult, CliFailure>;

} // namespace ZHLN

// "unknown argument ('--cubes')": the verdict in words, then the token when there
// is one. No reflection, so this stays in a library that links no engine symbols.
template <>
struct std::formatter<ZHLN::CliFailure, char>: std::formatter<std::string, char> {
    template <typename Context>
    auto format(const ZHLN::CliFailure& failure, Context& ctx) const {
        std::string text(ZHLN::DescribeCommandLineError(failure.code));
        if (!failure.token.empty()) {
            text += " ('";
            text += failure.token;
            text += "')";
        }
        return std::formatter<std::string, char>::format(text, ctx);
    }
};
