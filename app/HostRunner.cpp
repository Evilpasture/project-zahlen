// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include <Signal/CrashHandler.hpp>
#include <CommandLine/CommandLine.hpp>
#include <Zahlen/Core/Description.hpp>
#include <Zahlen/Core/Platform.hpp>
#include <Zahlen/Core/Print.hpp>
#include <Zahlen/Core/Reflection/Annotations.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IState.hpp>
#include <App/HostRunner.hpp>
#include <Zahlen/COM/EngineFactory.hpp>
#include <Zahlen/Threading/TaskSystem.hpp>
#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <memory>
#include <optional>
#include <print>
#include <string>
#include <string_view>
#include <thread>

namespace ZHLN {

namespace {
// Signal handlers retain the address of their state across individual runs.
// This is process-wide, not a member whose address could outlive its host.
auto SharedCrashState() -> CrashState& {
    static CrashState state;
    return state;
}
} // namespace

// Kept local to HostRunner so public <Zahlen/Config.hpp> stays independent of
// the CLI extension's <CommandLine/CommandLine.hpp> annotations.
struct EngineEnvDefaults {
    std::optional<ValidationMode> validationMode ZHLN_ANNOTATION(CLI::Env<"ZHLN_VALIDATION"> {}, = CLI::KebabEnum {});
    std::optional<bool>           headless       ZHLN_ANNOTATION(CLI::Env<"ZHLN_HEADLESS"> {});
};

struct HostPacingOptions {
    uint32_t fpsLimit ZHLN_ANNOTATION(Description<"Cap frame rate in frames per second (0: unlimited)"> {}) = 0;
};

// Process commands are host-owned: no flag handler lives in the engine, and
// `zahlen_command_line` stays usable by non-engine utilities without `EngineConfig`.
auto ParseEngineConfig(
    std::span<char* const> args, EngineConfig& config, std::span<const CLI::Flag> extraFlags, CLI::ParseConfig parseConfig
) -> std::expected<EngineCliResult, CLI::Failure> {
    // Environment defaults are applied before CLI flags parse, so explicit CLI
    // values always have the final say.
    EngineEnvDefaults envDefaults {};
    CLI::LoadEnv(envDefaults);
    if (envDefaults.validationMode) {
        config.validationMode = *envDefaults.validationMode;
    } else if (const char* env = std::getenv("ZHLN_VALIDATION")) {
        // Legacy boolean/alias forms retained alongside Off|On|GPU / off|on|gpu.
        const std::string_view value(env);
        if (value == "false" || value == "0" || value == "no") {
            config.validationMode = ValidationMode::Off;
        } else if (value == "gpu_assisted") {
            config.validationMode = ValidationMode::GPU;
        } else if (value == "true" || value == "1" || value == "yes") {
            config.validationMode = ValidationMode::On;
        }
    }
    if (envDefaults.headless) {
        config.headless = *envDefaults.headless;
    }
    static constexpr std::array docs = {
        CLI::EnvDoc {.name = "ZHLN_VALIDATION", .value = "Off|On|GPU", .description = "Vulkan validation mode (overridden by --validation-mode)"},
        CLI::EnvDoc {.name = "ZHLN_HEADLESS", .value = "off|on", .description = "Run without creating an OS window"},
        CLI::EnvDoc {.name = "ZHLN_NO_GPU_CULLING", .value = "1", .description = "Diagnostic: force CPU frustum culling"},
    };
    if (parseConfig.environmentDocs.empty()) {
        parseConfig.environmentDocs = docs;
    }
    bool              graphRequested = false;
    HostPacingOptions pacing {};
    CLI::Parser       cli;

    auto parsed = cli.Bind(config)
                      .Bind(pacing)
                      .Add({
                          .key         = "--print-graph",
                          .placeholder = "[none|fxaa|smaa]",
                          .description = "Print the compile-time render graph and stop",
                          .action      = [&graphRequested](std::string_view value) -> std::expected<void, CLI::Error> {
                              std::string mode(value);
                              std::ranges::transform(mode, mode.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                              AAMode selected = AAMode::SMAA;
                              if (mode == "none") {
                                  selected = AAMode::None;
                              } else if (mode == "fxaa") {
                                  selected = AAMode::FXAA;
                              } else if (mode.empty() || mode == "smaa") {
                                  selected = AAMode::SMAA;
                              } else {
                                  return std::unexpected(CLI::Error::InvalidValue);
                              }
                              std::println("{}", std::string_view(COM::RenderGraphDump(selected)));
                              graphRequested = true;
                              return {};
                          },
                      })
                      .Add({
                          .key         = "--debug-attach",
                          .description = "Wait for an external debugger before startup",
                          .action      = [](std::string_view) -> std::expected<void, CLI::Error> {
                              std::println("Waiting for debugger attachment. PID: {}\nPress ENTER to continue...", GetPID());
                              std::fgetc(stdin);
                              return {};
                          },
                      })
                      .Extend(extraFlags)
                      .Parse(args, parseConfig);
    if (!parsed) {
        return std::unexpected(parsed.error());
    }
    if (!parsed->helpRequested && !parsed->versionRequested && !graphRequested &&
        (config.width == 0 || config.height == 0 || config.width > 16384 || config.height > 16384)) {
        // The size is runtime data, and it is the whole subject of this verdict.
        return std::unexpected(CLI::Failure {
            .code  = CLI::Error::InvalidValue,
            .token = std::format("{}x{}", config.width, config.height),
        });
    }
    return EngineCliResult {
        .helpRequested    = parsed->helpRequested,
        .versionRequested = parsed->versionRequested,
        .graphRequested   = graphRequested,
        .fpsLimit         = pacing.fpsLimit,
    };
}

struct ProcessScope::Impl {
    TaskSystem::Scope tasks;
};

ProcessScope::ProcessScope() {
    SetupSignalHandler(SharedCrashState());
    Platform::Init();
    _impl = std::make_unique<Impl>(); // starts workers only after platform setup
}

ProcessScope::~ProcessScope() = default;

void ProcessScope::PollCrashes(IEngine* engine) {
    struct Diagnostics {
        IEngine* engine;
        void TraceDiagnostics() const { engine->State()->TraceDiagnostics(); }
    } target {engine};
    if (engine) CheckForCrashes(SharedCrashState(), &target);
    else CheckForCrashes(SharedCrashState());
}

FramePacer::FramePacer(uint32_t maxFramesPerSecond) noexcept: _targetFrameTime(maxFramesPerSecond > 0 ? 1.0 / static_cast<double>(maxFramesPerSecond) : 0.0) {
}

auto FramePacer::DisplayPaced(std::optional<float> pacedDt) const noexcept -> bool {
    constexpr double kFpsCapSlack = 1.05;
    return pacedDt.has_value() && (_targetFrameTime == 0.0 || _targetFrameTime <= static_cast<double>(*pacedDt) * kFpsCapSlack);
}

auto FramePacer::SelectDelta(float wallDt, std::optional<float> pacedDt) const noexcept -> float {
    return DisplayPaced(pacedDt) ? *pacedDt : wallDt;
}

void FramePacer::EndFrame(Clock::TimePoint frameStart, std::optional<float> pacedDt) const noexcept {
    if (_targetFrameTime <= 0.0 || DisplayPaced(pacedDt)) {
        return;
    }
    const auto   now     = Clock::SteadyClock::now();
    const double elapsed = std::chrono::duration<double>(now - frameStart).count();
    if (elapsed >= _targetFrameTime) {
        return;
    }
    const double sleepTime = _targetFrameTime - elapsed;
    if (sleepTime > 0.002) {
        std::this_thread::sleep_for(std::chrono::microseconds(static_cast<int64_t>((sleepTime - 0.001) * 1e6)));
    }
    while (std::chrono::duration<double>(Clock::SteadyClock::now() - frameStart).count() < _targetFrameTime) {
        CPURelax();
    }
}

} // namespace ZHLN
