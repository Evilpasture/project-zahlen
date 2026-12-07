// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

// Diagnostic document/fallback host. Application owns the engine reference,
// process scope, GUI context/font atlas and explicit frame staging.
#include "SceneDocument.hpp"
#include <cstdio>
#if defined(ZHLN_SCENE_HOST_HAS_CONSOLE)
#include <Console/ConsoleDebugger.hpp>
#endif
#include <vector>
#if defined(ZHLN_SCENE_HOST_HAS_TERRAIN)
#include "TerrainDiagnostic.hpp"
#endif
#include <FallbackScene/FallbackScene.hpp>
#include <Toolkit/Graphics/ResourceScope.hpp>
#include <UI/HostUI.hpp>
#include <Zahlen/App.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/Log.hpp>
#include <Zahlen/QualityPresets.hpp>
#include <Zahlen/Render/Info.hpp>
#if defined(ZHLN_SCENE_HOST_HAS_DISCORD)
#include <Discord/RichPresence.hpp>
#endif
#include <array>
#include <chrono>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <format>
#include <memory>
#include <string>
#include <string_view>
#include <Zahlen/Core/Reflection/EnumFormat.hpp>
#include <Zahlen/COM/ILogger.hpp>
#include <Zahlen/COM/LoggerView.hpp>

namespace SceneHost {
// This host's own composition failures: which part of the scene it could not
// stand up. They were sentences in a std::string, which said the same thing worse
// -- no test could assert on one, and every run allocated it. The cause below them
// is still the component's own code; this is what the host adds.
enum class SceneHostError : uint8_t {
    MissingImporterRegistry ZHLN_ANNOTATION(
        ZHLN::Description<"The host has no importer registry, so no scene document can be built"> {}
    ) = 1,
    TerrainConflictsWithScene ZHLN_ANNOTATION(ZHLN::Description<"The terrain demo and a scene document are mutually exclusive"> {}),
    TerrainNotBuilt ZHLN_ANNOTATION(ZHLN::Description<"This build has no terrain composition compiled in, so the terrain demo cannot run"> {}),
    ConsoleNotBuilt ZHLN_ANNOTATION(ZHLN::Description<"This build has no console, so --console could not be honoured"> {}),
};
} // namespace SceneHost

namespace {

using SceneHost::SceneHostError;
struct HostLaunchConfig {
    std::filesystem::path scenePath;
    bool                  rasterOnly         = false;
    bool                  terrainDemo        = false;
    std::vector<std::string> consoleCommands;
};

struct DiagnosticHost {
    HostLaunchConfig*                            launch;
    // Borrowed from the app that owns the registry: this host builds scenes from
    // documents, and only the importer registry can turn a path into one.
    ZHLN::IAssetImporters*                  importers = nullptr;
    ZHLN::FallbackScene::DefaultPreset           fallback;
    ZHLN::ResourceScope                          sceneFallbackResources;
    std::unique_ptr<ZHLN::HostUI>                hostUI;
#if defined(ZHLN_SCENE_HOST_HAS_DISCORD)
    std::unique_ptr<ZHLN::Discord::PresenceClient> presence;
#endif
#if defined(ZHLN_SCENE_HOST_HAS_TERRAIN)
    ZHLN::Tools::TerrainDiagnostic terrainDemo;
#endif
#if defined(ZHLN_SCENE_HOST_HAS_CONSOLE)
    ZHLN::GameConsole console;
#endif
    float dt = 0;
    auto  Start(ZHLN::IEngine& engine) -> std::expected<void, ZHLN::AppFailure> {
        if (importers == nullptr) {
            return std::unexpected(ZHLN::AppFailure::From(ZHLN::AppError::SceneInitFailed, SceneHostError::MissingImporterRegistry));
        }
        hostUI = std::make_unique<ZHLN::HostUI>(engine);
#if defined(ZHLN_SCENE_HOST_HAS_DISCORD)
        presence = std::make_unique<ZHLN::Discord::PresenceClient>("1548152303939358720");
        if (const auto started = presence->Start(); !started) {
            ZHLN::Log<ZHLN::LogSeverity::Warning>("Failed to start presence: {}", ZHLN::Reflect::EnumToString(started.error()));
            presence.reset();
        } else {
            ZHLN::Discord::RichPresence activity;
            activity.details        = "Testing Zahlen Engine";
            activity.state          = "Exploring World";
            activity.startTimestamp = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
            activity.largeImage     = "logo";
            activity.largeText      = "Zahlen Engine v" ZHLN_VERSION_STR;
            presence->SetActivity(std::move(activity));
        }
#endif
        if (launch->terrainDemo) {
            if (!launch->scenePath.empty())
                return std::unexpected(ZHLN::AppFailure(
                    ZHLN::AppError::InvalidArguments, ZHLN::ErrorSummary::Of(SceneHostError::TerrainConflictsWithScene),
                    launch->scenePath.string()
                ));
#if defined(ZHLN_SCENE_HOST_HAS_TERRAIN)
            if (auto started = terrainDemo.Start(engine, *importers, !launch->rasterOnly); !started)
                return started;
#else
            // This build has no terrain composition compiled in: the host cannot
            // run what it was asked for, and the phase says so.
            return std::unexpected(ZHLN::AppFailure::From(ZHLN::AppError::SceneInitFailed, SceneHostError::TerrainNotBuilt));
#endif
        } else if (launch->scenePath.empty()) {
            fallback.BuildFallbackScene(engine, *importers, {.buildBLAS = !launch->rasterOnly});
        } else if (!ZHLN::Tools::LoadSceneDocument(
                       engine, *importers, launch->scenePath, {.buildBLAS = !launch->rasterOnly}, &sceneFallbackResources
                   )) {
            engine.ClearScene();
            ZHLN::Log<ZHLN::LogSeverity::Warning>("continuing with the default scene after '{}' failed.", launch->scenePath.string());
        }
#if defined(ZHLN_SCENE_HOST_HAS_CONSOLE)
        for (const auto& command: launch->consoleCommands) {
            console.AddHistory(command);
            ZHLN::ConsoleDebugger::Execute(engine, console, command);
        }
        for (size_t i = 0; i < console.GetEntryCount(); ++i) {
            const auto entry = console.GetEntry(i);
            if (!entry) continue;
            const std::string_view line = entry->text;
            [[maybe_unused]] const float r = entry->color.r, g = entry->color.g, b = entry->color.b, a = entry->color.a;
            ZHLN::Log(engine.Logger(), "{}", line);
        }
#else
        if (!launch->consoleCommands.empty())
            return std::unexpected(ZHLN::AppFailure::From(ZHLN::AppError::SceneInitFailed, SceneHostError::ConsoleNotBuilt));
#endif

        return {};
    }
    auto Tick(ZHLN::IEngine& engine, float delta) -> std::expected<void, ZHLN::AppFailure> {
        dt = delta;
        if (fallback.IsActive())
            fallback.Update(engine, delta);
#if defined(ZHLN_SCENE_HOST_HAS_TERRAIN)
        if (auto updated = terrainDemo.Tick(engine, delta); !updated)
            return updated;
#endif
        if (!engine.IsRunning())
            return {};
        hostUI->BeginFrame();
#if defined(ZHLN_SCENE_HOST_HAS_TERRAIN)
        if (terrainDemo.active)
            return terrainDemo.DrawUI(engine, *hostUI);
#endif
        const auto result = fallback.DrawUI(engine, *hostUI, dt);
        if (!result.HasValue()) {
            // The preset's UI draw answers in COM::Error; the layer answers in the
            // host's phase and carries the cause. App::ExitStatus is the one line.
            return std::unexpected(ZHLN::AppFailure::From(ZHLN::AppError::FrameTickFailed, result.Error()));
        }
        return {};
    }
    auto BeforeRender(ZHLN::IEngine& engine, float delta) -> std::expected<void, ZHLN::AppFailure> {
#if defined(ZHLN_SCENE_HOST_HAS_TERRAIN)
        return terrainDemo.BeforeRender(engine, delta);
#else
        return {};
#endif
    }
    void Stop(ZHLN::IEngine& engine) {
#if defined(ZHLN_SCENE_HOST_HAS_TERRAIN)
        terrainDemo.Stop(engine);
#endif
        // External workers/callbacks and the preset's retained engine reference
        // are retired while Application's process/task scope is still alive.
#if defined(ZHLN_SCENE_HOST_HAS_DISCORD)
        presence.reset();
#endif
        fallback.ClearFallback();
        sceneFallbackResources.Reset();
        hostUI.reset();
    }
};
} // namespace

int main(int argc, char* argv[]) {
    HostLaunchConfig launch;
    const std::array handlers = {
        ZHLN::CliFlag {
            .key         = "--console-command",
            .placeholder = "<command>",
            .description = "Execute a COM debugger command after scene creation (repeatable)",
            .action      = [&](std::string_view command) -> std::expected<void, ZHLN::CommandLineError> {
                if (command.empty())
                    return std::unexpected(ZHLN::CommandLineError::MissingValue);
                launch.consoleCommands.emplace_back(command);
                return {};
            }
        },
        ZHLN::CliFlag {
            .key         = "--scene",
            .placeholder = "<file.toml|file.lua>",
            .description = "Instantiate a prepared TOML or Lua scene recipe on boot",
            .action      = [&](std::string_view value) -> std::expected<void, ZHLN::CommandLineError> {
                if (value.empty())
                    return std::unexpected(ZHLN::CommandLineError::MissingValue);
                launch.scenePath = value;
                return {};
            }
        },
        ZHLN::CliFlag {
            .key         = "--terrain-demo",
            .description = "Run the COM snow terrain / heightfield / combat host demo",
            .action      = [&](std::string_view) -> std::expected<void, ZHLN::CommandLineError> {
                launch.terrainDemo = true;
                return {};
            }
        },
        ZHLN::CliFlag {
            .key         = "--raster-only",
            .description = "Explicitly skip BLAS construction for scene geometry",
            .action      = [&](std::string_view) -> std::expected<void, ZHLN::CommandLineError> {
                launch.rasterOnly = true;
                return {};
            }
        },
    };
    auto app = ZHLN::App(ZHLN::EngineConfig {.appName = "Zahlen Scene Host"});
    app.WithCliOptions(handlers);

    app.AddLayer(DiagnosticHost {.launch = &launch, .importers = app.Importers()});
    return app.Main(argc, argv);
}
