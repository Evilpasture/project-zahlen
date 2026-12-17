// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "TestsFramework.hpp"
#include <CommandLine/CommandLine.hpp>
#include <Zahlen/Config.hpp>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {

enum class ExactMode : uint8_t { Fast, Safe };
enum class KebabMode : uint8_t { AlphaBeta, GammaRay };

struct ToolNestedOptions {
    uint32_t retries = 1;
};

struct ToolOptions {
    uint32_t count ZHLN_ANNOTATION(
        ZHLN::CLI::Range<0, 16> {},
        = ZHLN::CLI::Short<'c'> {},
        = ZHLN::CLI::Env<"ZHLN_TEST_CLI_COUNT"> {}
    ) = 2;
    bool enabled ZHLN_ANNOTATION(
        ZHLN::CLI::Env<"ZHLN_TEST_CLI_DISABLE"> {},
        = ZHLN::CLI::Negated {}
    ) = true;
    ExactMode                exact = ExactMode::Fast;
    std::optional<KebabMode> mode ZHLN_ANNOTATION(ZHLN::CLI::KebabEnum {});
    std::filesystem::path    output;
    std::vector<std::string> plugin;
    ToolNestedOptions        nested {};
};

struct CommandLineTestSuite {
    struct Tests {
        std::expected<void, ZHLN::Test::TestFailure> standalone_cli_isolates_tool_flags() {
            bool seenCustom = false;
            const std::array flags = {
                ZHLN::CLI::Flag {
                    .key = "--custom", .shortKey = "-c", .description = "Custom standalone flag",
                    .action = [&](std::string_view) -> std::expected<void, ZHLN::CLI::Error> {
                        seenCustom = true;
                        return {};
                    },
                },
            };
            char program[] = "tool";
            char custom[] = "-c";
            char* okArgs[] = {program, custom};
            auto ok = ZHLN::CLI::Parse(okArgs, flags, ZHLN::CLI::ParseConfig {.printHelpOnError = false});
            ZHLN::Test::ExpectTrue(ok.has_value());
            ZHLN::Test::ExpectTrue(seenCustom);

            // EngineConfig is only bound by ParseEngineConfig in app/HostRunner;
            // the standalone CLI never installs engine flags for offline tools.
            char engineFlag[] = "--vsync=off";
            char* rejectedArgs[] = {program, engineFlag};
            auto rejected = ZHLN::CLI::Parse(rejectedArgs, flags, ZHLN::CLI::ParseConfig {.printHelpOnError = false});
            ZHLN::Test::ExpectFalse(rejected.has_value());
            if (!rejected) ZHLN::Test::ExpectEq(rejected.error(), ZHLN::CLI::Error::UnknownArgument);
            return {};
        }

        std::expected<void, ZHLN::Test::TestFailure> generic_cli_keeps_typed_action_errors_and_stop_requests() {
            std::string_view value;
            const std::array flags = {
                ZHLN::CLI::Flag {
                    .key = "--name", .placeholder = "<text>",
                    .action = [&](std::string_view input) -> std::expected<void, ZHLN::CLI::Error> {
                        if (input.empty()) return std::unexpected(ZHLN::CLI::Error::MissingValue);
                        value = input;
                        return {};
                    },
                },
            };
            char program[] = "tool";
            char name[] = "--name";
            char text[] = "world one";
            char help[] = "--help";
            char* args[] = {program, name, text, help};
            auto parsed = ZHLN::CLI::Parse(args, flags, ZHLN::CLI::ParseConfig {.printHelpOnError = false});
            ZHLN::Test::ExpectTrue(parsed.has_value());
            if (parsed) ZHLN::Test::ExpectTrue(parsed->helpRequested);
            ZHLN::Test::ExpectTrue(value == "world one");

            char* missing[] = {program, name};
            auto error = ZHLN::CLI::Parse(missing, flags, ZHLN::CLI::ParseConfig {.printHelpOnError = false});
            ZHLN::Test::ExpectFalse(error.has_value());
            if (!error) ZHLN::Test::ExpectEq(error.error(), ZHLN::CLI::Error::MissingValue);
            return {};
        }

        std::expected<void, ZHLN::Test::TestFailure> reflected_parser_binds_structs_and_repeatable_vectors() {
            ToolOptions        opts {};
            ZHLN::CLI::Parser  parser;
            parser.Bind(opts);

            char prog[]    = "tool";
            char cFlag[]   = "-c";
            char cVal[]    = "7";
            char exact[]   = "--exact=Safe";
            char mode[]    = "--mode=gamma-ray";
            char out[]     = "--output=out/frame.png";
            char p1Flag[]  = "--plugin";
            char p1Val[]   = "assets";
            char p2[]      = "--plugin=custom.so";
            char retries[] = "--nested-retries=4";
            char* args[]   = {prog, cFlag, cVal, exact, mode, out, p1Flag, p1Val, p2, retries};

            const auto ok = parser.Parse(args, ZHLN::CLI::ParseConfig {.printHelpOnError = false});
            ZHLN::Test::ExpectTrue(ok.has_value());
            ZHLN::Test::ExpectEq(opts.count, 7u);
            ZHLN::Test::ExpectEq(opts.exact, ExactMode::Safe);
            ZHLN::Test::ExpectTrue(opts.mode.has_value());
            if (opts.mode) ZHLN::Test::ExpectEq(*opts.mode, KebabMode::GammaRay);
            ZHLN::Test::ExpectTrue(opts.output == std::filesystem::path("out/frame.png"));
            ZHLN::Test::ExpectEq(opts.plugin.size(), size_t(2));
            if (opts.plugin.size() == 2) {
                ZHLN::Test::ExpectTrue(opts.plugin[0] == "assets");
                ZHLN::Test::ExpectTrue(opts.plugin[1] == "custom.so");
            }
            ZHLN::Test::ExpectEq(opts.nested.retries, 4u);

            char badRange[] = "--count=99";
            char* rangeArgs[] = {prog, badRange};
            const auto rangeErr = parser.Parse(rangeArgs, ZHLN::CLI::ParseConfig {.printHelpOnError = false});
            ZHLN::Test::ExpectFalse(rangeErr.has_value());
            if (!rangeErr) ZHLN::Test::ExpectEq(rangeErr.error(), ZHLN::CLI::Error::InvalidValue);

            char badCase[] = "--exact=safe";
            char* caseArgs[] = {prog, badCase};
            const auto caseErr = parser.Parse(caseArgs, ZHLN::CLI::ParseConfig {.printHelpOnError = false});
            ZHLN::Test::ExpectFalse(caseErr.has_value());
            if (!caseErr) ZHLN::Test::ExpectEq(caseErr.error(), ZHLN::CLI::Error::InvalidValue);

            char* missingPlugin[] = {prog, p1Flag};
            const auto missingErr = parser.Parse(missingPlugin, ZHLN::CLI::ParseConfig {.printHelpOnError = false});
            ZHLN::Test::ExpectFalse(missingErr.has_value());
            if (!missingErr) ZHLN::Test::ExpectEq(missingErr.error(), ZHLN::CLI::Error::MissingValue);

            parser.Add(ZHLN::CLI::Flag {.key = "--count", .action = [](std::string_view) -> std::expected<void, ZHLN::CLI::Error> { return {}; }});
            char* emptyArgs[] = {prog};
            const auto dupErr = parser.Parse(emptyArgs, ZHLN::CLI::ParseConfig {.printHelpOnError = false});
            ZHLN::Test::ExpectFalse(dupErr.has_value());
            if (!dupErr) ZHLN::Test::ExpectEq(dupErr.error(), ZHLN::CLI::Error::DuplicateFlag);
            return {};
        }

        std::expected<void, ZHLN::Test::TestFailure> load_env_preserves_defaults_without_cli_registration() {
            ToolOptions opts {};
            ZHLN::CLI::LoadEnv(opts);
            ZHLN::Test::ExpectEq(opts.count, 2u);
            ZHLN::Test::ExpectTrue(opts.enabled);
            ZHLN::Test::ExpectTrue(opts.plugin.empty());
            return {};
        }

        std::expected<void, ZHLN::Test::TestFailure> canonical_engine_config_needs_no_translation() {
            const ZHLN::EngineConfig config {
                .appName = "ConfigOnly", .vsync = false, .fullscreen = true,
                .validationMode = ZHLN::ValidationMode::Off, .headless = true,
                .fpsLimit = 144,
            };
            ZHLN::Test::ExpectEq(config.width, 1280u);
            ZHLN::Test::ExpectEq(config.height, 720u);
            ZHLN::Test::ExpectFalse(config.vsync);
            ZHLN::Test::ExpectTrue(config.fullscreen);
            ZHLN::Test::ExpectTrue(config.headless);
            ZHLN::Test::ExpectEq(config.validationMode, ZHLN::ValidationMode::Off);
            ZHLN::Test::ExpectEq(config.fpsLimit, 144u);
            return {};
        }
    };
};

} // namespace
