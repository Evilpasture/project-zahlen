// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include <App/App.hpp>
#include <App/HostRunner.hpp>
#include <CommandLine/CommandLine.hpp>
#include <Screenshot/Screenshot.hpp>
#include <Zahlen/COM/ILogger.hpp>
#include <Zahlen/Core/Description.hpp>
#include <Zahlen/Core/Reflection/Annotations.hpp>
#include <cstdint>
#include <expected>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ZHLN {

namespace {

struct BuiltinHostOptions {
    uint32_t frames                  ZHLN_ANNOTATION(Description<"Close after this many completed frames (0: unlimited)"> {})               = 0;
    std::string capture              ZHLN_ANNOTATION(Description<"Capture a PNG after --frames completed frames (default: 1) and exit"> {}) = {};
    std::vector<std::string> plugin  ZHLN_ANNOTATION(Description<"Load a COM::IPlugin shared library plugin (repeatable)"> {})                = {};
};

struct FrameLimitLayer {
    uint32_t limit = 0;

    void AfterTick(IEngine& engine) const noexcept {
        if (engine.CurrentFrame() >= limit) {
            engine.RequestClose();
        }
    }
};

struct CliCaptureLayer {
    Screenshot::CaptureLayer    capture;
    std::string                 path;
    Screenshot::CaptureOutcome* outcome = nullptr;

    CliCaptureLayer(std::string outputPath, uint32_t afterFrames, Screenshot::CaptureOutcome& out)
        : capture(outputPath, afterFrames, out), path(std::move(outputPath)), outcome(&out) {
    }

    void Start(IEngine& engine) noexcept {
        capture.Start(engine);
    }

    void AfterTick(IEngine& engine) {
        capture.AfterTick(engine);
        if (outcome->Succeeded()) {
            ILogger::Info(engine.Logger(),
                "Wrote {}x{} PNG '{}'.", outcome->extent.width, outcome->extent.height, path
            );
        }
    }
};

} // namespace

// Kept in its own translation unit so hosts that only call App::Run() or
// App::Main() without arguments do not pull CLI parsing, screenshot capture,
// or named-plugin manifest resolution out of the static archives.
auto App::RunFromCLI(
    App&&                            app,
    EngineConfig                     config,
    std::span<char* const>           args,
    const Update&                    update,
    std::optional<DeviceLostReport>* outDeviceLost
) -> AppRunResult {
    BuiltinHostOptions hostOptions {};
    ZHLN::CLI::Parser  cli = app._cli;
    cli.Bind(hostOptions);
    const CLI::ParseConfig parseCfg {.programTitle = std::string_view(config.appName)};
    auto                   parsed = ParseEngineConfig(args, config, cli.Flags(), parseCfg);
    if (!parsed) {
        // The parser answers with a value -- its verdict, and the token it choked
        // on -- and writes no error line, because only this layer's ExitStatus
        // prints. One failure, one line, and the line names the flag.
        return std::unexpected(AppFailure(
            AppError::InvalidArguments, ErrorSummary::Of(parsed.error().code), parsed.error().token
        ));
    }
    if (parsed->helpRequested) {
        return AppExitReason::CliHelpRequested;
    }
    if (parsed->versionRequested) {
        return AppExitReason::CliVersionRequested;
    }
    if (parsed->graphRequested) {
        return AppExitReason::CliGraphRequested;
    }

    for (const auto& spec: hostOptions.plugin) {
        app.LoadPlugin(spec);
    }

    std::vector<LayerSlot>     hostLayers;
    Screenshot::CaptureOutcome captureOutcome;
    const uint32_t             captureFrame = hostOptions.frames > 0 ? hostOptions.frames : 1u;
    if (!hostOptions.capture.empty()) {
        // CaptureLayer closes the engine once captureFrame completes (success or
        // failure), so --capture already enforces the frame budget on its own.
        hostLayers.push_back(MakeLayerSlot<CliCaptureLayer>(hostOptions.capture, captureFrame, captureOutcome));
    } else if (hostOptions.frames > 0) {
        hostLayers.push_back(MakeLayerSlot<FrameLimitLayer>(hostOptions.frames));
    }

    auto result = RunConfigured(std::move(app), config, update, parsed->fpsLimit, std::move(hostLayers), outDeviceLost);
    if (!result || hostOptions.capture.empty() || captureOutcome.Succeeded()) {
        return result;
    }
    if (captureOutcome.status == Screenshot::CaptureStatus::ReadFailed) {
        return std::unexpected(AppFailure(AppError::CaptureReadFailed));
    }
    if (captureOutcome.status == Screenshot::CaptureStatus::WriteFailed) {
        return std::unexpected(AppFailure(AppError::CaptureWriteFailed, std::move(hostOptions.capture)));
    }
    return std::unexpected(AppFailure(AppError::CaptureClosedEarly, std::format("{}", captureFrame)));
}

} // namespace ZHLN
