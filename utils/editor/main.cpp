// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
// Dedicated host-owned paused editor loop. No native Engine or registry bridge.
#include "EditorSession.hpp"
#include <Assets/AssetLibrary.hpp>
#include <Assets/AssetServices.hpp>
#include <Assets/SceneResourceCache.hpp>
#include <cstdio>
#include <FallbackScene/FallbackScene.hpp>
#include <SceneDocument.hpp>
#include <Zahlen/COM/EngineFactory.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/COM/IServiceRegistry.hpp>
#include <Zahlen/COM/IWindowHost.hpp>
#include <CommandLine/CommandLine.hpp>
#include <Zahlen/Core/Reflection/EnumFormat.hpp>
#include <App/HostAssets.hpp>
#include <App/HostRunner.hpp>
#include <array>
#include <charconv>
#include <cstdlib>
#include <span>
#include <print>
#include <string_view>

namespace {
// One cause, one line. The engine, the scene plugin and the document reader each
// answer in the code the component that raises it owns, so the host prints that
// code where it gives up: nothing is translated into an editor code first, and
// nothing is printed twice.
template <typename E>
[[nodiscard]] auto Report(std::string_view what, const E& failure) -> int {
    std::println(stderr, "[WorldEditor] {} failed: {}", what, ZHLN::COM::FormatError(failure));
    return EXIT_FAILURE;
}

auto Run(const ZHLN::EngineConfig& config, const std::filesystem::path& scenePath, uint32_t frames, uint32_t fpsLimit, bool rasterOnly) -> int {
    using namespace ZHLN;
    ProcessScope process;
    auto         created = CreateEngine(config);
    if (!created)
        return Report("engine creation", created.error());
    auto engine = std::move(*created);

    // The host owns the mounts and the formats; the engine caches what an
    // importer registers and never sees a path.
    auto hostAssets = Host::HostAssets::Create();
    if (!hostAssets) {
        std::println(stderr, "[WorldEditor] host assets could not be created");
        return EXIT_FAILURE;
    }
    // This host creates its engine without App, so it installs the asset
    // services itself and owns them for the process lifetime.
    auto assetServices = Assets::InstallAssetServices(*engine.Get());
    if (!assetServices) {
        std::println(stderr, "[WorldEditor] asset services could not be installed");
        return EXIT_FAILURE;
    }

    HostUI ui(*engine.Get());
    if (scenePath.empty()) {
        auto description                  = FallbackScene::DefaultPreset::FallbackScene();
        description.camera.position       = {0, 20, 40};
        description.camera.pitch          = -20;
        description.environment.enableRTR = !rasterOnly;
        if (auto scene = Scene::Instantiate(*engine.Get(), description, *hostAssets, {.buildBLAS = !rasterOnly}); !scene)
            return Report("scene instantiation", scene.error());
    } else {
        auto description = Tools::ReadSceneDocument(scenePath);
        if (!description)
            return Report("scene document read", description.error());
        if (auto valid = Scene::Validate(*assetServices.library, *description); !valid)
            return Report("scene validation", valid.error());
        engine->ClearScene();
        if (auto scene = Scene::Instantiate(*engine.Get(), *description, *hostAssets, {.buildBLAS = !rasterOnly}); !scene) {
            engine->ClearScene();
            return Report("scene instantiation", scene.error());
        }
    }
    Editor::Session editor;
    if (auto started = editor.Start(*engine.Get(), !rasterOnly); !started) {
        std::println(stderr, "[WorldEditor] session start failed: {}", started.error());
        return EXIT_FAILURE;
    }
    engine->WindowHost()->FocusWindow(engine->WindowHost()->PrimaryWindow());
    Clock                          clock({.maxDeltaTime = .1f});
    FramePacer                     pacer(fpsLimit);
    std::expected<void, ZHLN::Editor::SessionFailure> result;
    while (engine->IsRunning() && (!frames || engine->CurrentFrame() < frames)) {
        auto begin = FramePacer::BeginFrame();
        ProcessScope::PollCrashes(engine.Get());
        engine->ProcessEvents();
        if (!engine->IsRunning())
            break;
        auto paced  = engine->Graphics()->PacedDeltaTime();
        auto pacing = paced.HasValue() ? std::optional<float>(paced.Value()) : std::nullopt;
        result      = editor.Frame(*engine.Get(), ui, pacer.SelectDelta(clock.Tick(), pacing));
        if (!result)
            break;
        pacer.EndFrame(begin, pacing);
    }
    editor.Stop(*engine.Get());
    if (!result) {
        // The one line for the one cause: SessionFailure prints the session's code
        // and, when the failure came from below, the engine's own code beside it.
        std::println(stderr, "[WorldEditor] failed: {}", result.error());
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
} // namespace
int main(int argc, char** argv) {
    using namespace ZHLN;
    EngineConfig          config {.appName = "Zahlen World Editor"};
    std::filesystem::path scenePath;
    uint32_t              frames     = 0;
    bool                  rasterOnly = false;
    const std::array      flags {
        CLI::Flag {
            .key         = "--scene",
            .placeholder = "<file.toml|file.lua>",
            .description = "Open a scene document",
            .action      = [&](std::string_view value) -> std::expected<void, CLI::Error> {
                if (value.empty())
                    return std::unexpected(CLI::Error::MissingValue);
                scenePath = value;
                return {};
            }
        },
        CLI::Flag {
            .key         = "--frames",
            .placeholder = "<count>",
            .description = "Close after a bounded number of rendered frames",
            .action      = [&](std::string_view value) -> std::expected<void, CLI::Error> {
                uint32_t parsed   = 0;
                auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), parsed);
                if (error != std::errc {} || end != value.data() + value.size() || !parsed)
                    return std::unexpected(CLI::Error::MissingValue);
                frames = parsed;
                return {};
            }
        },
        CLI::Flag {
            .key         = "--raster-only",
            .description = "Do not build ray tracing acceleration structures",
            .action      = [&](std::string_view) -> std::expected<void, CLI::Error> {
                rasterOnly = true;
                return {};
            }
        }
    };
    auto parsed = ParseEngineConfig(std::span(argv, size_t(argc)), config, flags);
    if (!parsed) {
        std::println(stderr, "[WorldEditor] command line: {}", parsed.error());
        return EXIT_FAILURE;
    }
    if (parsed->helpRequested || parsed->versionRequested || parsed->graphRequested)
        return EXIT_SUCCESS;
    if (config.headless && !frames) {
        std::println(stderr, "[WorldEditor] headless use requires bounded --frames");
        return EXIT_FAILURE;
    }
    return Run(config, scenePath, frames, parsed->fpsLimit, rasterOnly);
}
