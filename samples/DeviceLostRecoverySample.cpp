// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

// Exercises synchronous graphics device recreation and device-lost callback recovery over COM.

#include <Assets/AssetLibrary.hpp>
#include <Assets/AssetServices.hpp>
#include <Assets/SceneResourceCache.hpp>
#include <print>
#include <cstdio>
#include <Signal/CrashHandler.hpp>
#include <Zahlen/COM/EngineFactory.hpp>
#include <Zahlen/COM/IActionContext.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IWindowHost.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/COM/IPlugin.hpp>
#include <Zahlen/COM/ISceneResourceCache.hpp>
#include <Zahlen/COM/IServiceRegistry.hpp>
#include <App/ConfigCli.hpp>
#include <Zahlen/Core/COM/Contract.hpp>
#include <Zahlen/Core/Platform.hpp>
#include <Zahlen/Core/Reflection/Annotations.hpp>
#include <Zahlen/Core/SharedLibrary.hpp>
#include <Zahlen/Core/String.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/Physics/PhysicsShapes.hpp>
#include <Zahlen/Physics/PhysicsValues.hpp>
#include <Zahlen/Render/ResourceScope.hpp>
#include "PrimitiveEntity.hpp"
#include <Zahlen/Engine/Clock.hpp>
#include <FileSystem/Paths.hpp>
#include <App/HostAssets.hpp>
#include <Zahlen/Input/Input.hpp>
#include <Zahlen/Log.hpp>
#include <Zahlen/Math/Camera.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/Math/Vec4.hpp>
#include <App/PluginManifestRegistry.hpp>
#include <Zahlen/Threading/TaskSystem.hpp>
#include <Zahlen/COM/ILogger.hpp>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <Zahlen/COM/LoggerView.hpp>

namespace {

using ZHLN::FVec3;
using ZHLN::FVec4;

std::atomic<bool> g_ProvokeRequested {false};

struct HandleProvoke {
    ZHLN_ANNOTATION(ZHLN::SignalSafe {})
    void operator()(const ZHLN::SignalEvent&) const noexcept {
        g_ProvokeRequested.store(true, std::memory_order::relaxed);
    }
};

void InstallProvokeSignal() {
    ZHLN::SignalManager::RegisterSafeHandler<HandleProvoke {}>(ZHLN::Signal::User1);
    ZHLN::SignalManager::RegisterSafeHandler<HandleProvoke {}>(ZHLN::Signal::Quit);
}

inline constexpr float kAmbientExposure = 10.0f;
inline constexpr float kSunIntensity    = 28.0f;
inline const FVec3     kSunPosition {25.0f, 60.0f, 25.0f};
inline const FVec3     kSunColor {1.00f, 0.96f, 0.90f};
inline const FVec4     kSkyZenith {0.25f, 0.55f, 0.95f, 1.0f};
inline const FVec4     kSkyHorizon {0.70f, 0.85f, 1.00f, 1.0f};
inline const FVec4     kSkyGround {0.20f, 0.28f, 0.20f, 1.0f};

[[nodiscard]] auto EnvironmentU32(const char* name) -> uint32_t {
    const char* value = std::getenv(name);
    if (value == nullptr || value[0] == '\0') {
        return 0;
    }
    char*          end    = nullptr;
    const unsigned parsed = static_cast<unsigned>(std::strtoul(value, &end, 10));
    return end != value ? parsed : 0;
}

void ClearArena(ZHLN::IEngine& engine, std::span<const ZHLN::Entity> entities) {
    auto& ents = *engine.Entities();
    for (ZHLN::Entity entity : entities) {
        if (ents.IsAlive(entity)) {
            ents.Despawn(entity);
        }
    }
}

[[nodiscard]] auto BuildArena(
    ZHLN::IEngine& engine, std::span<const ZHLN::Entity> previous = {}
) -> std::vector<ZHLN::Entity> {
    ClearArena(engine, previous);
    auto cacheRef = engine.Services()->Query<ZHLN::ISceneResourceCache>();
    auto* cache = cacheRef.Get();
    std::vector<ZHLN::Entity> entities;
    auto& ents = *engine.Entities();

    ZHLN::GraphicsSettings gfx      = engine.Graphics()->Settings();
    gfx.environment.ambientExposure = kAmbientExposure;
    gfx.environment.skyZenith       = kSkyZenith;
    gfx.environment.skyHorizon      = kSkyHorizon;
    gfx.environment.skyGround       = kSkyGround;
    engine.Graphics()->ApplySettings(gfx);

    // Geometry and materials are acquired from the guaranteed scene cache.
    const auto pushSpawned = [&entities](ZHLN::Entity entity) {
        if (entity != ZHLN::Entity {}) entities.push_back(entity);
    };
    const auto addStatic = [&](const ZHLN::PrimitiveRecipe& recipe, ZHLN::Physics::Pose pose,
                               const ZHLN::MaterialConfig& material, const auto& shape) {
        const auto entity = ZHLN::Samples::ComposePrimitive(engine, cache, recipe, pose, material);
        if (entity == ZHLN::Entity {}) return ZHLN::Entity {};
        const auto body = engine.Simulation()->CreateStaticBody(shape, pose);
        if (!body.HasValue() || !ents.Attach(entity, ZHLN::Components::StaticBodyComponent {.bodyID = body.Value()})) {
            if (body.HasValue()) engine.Simulation()->DestroyBody(body.Value());
            ents.Despawn(entity);
            return ZHLN::Entity {};
        }
        return entity;
    };

    pushSpawned(addStatic(ZHLN::PrimitiveRecipe::Plane(24.0f), {},
        ZHLN::MaterialConfig::Basic(ZHLN::FVec4 {0.32f, 0.34f, 0.38f, 1.0f}), ZHLN::Physics::Plane {}));
    pushSpawned(addStatic(ZHLN::PrimitiveRecipe::Box(FVec3 {1.5f, 1.5f, 1.5f}),
        ZHLN::Physics::Pose {.position = {-3.0, 1.5, 0.0}},
        ZHLN::MaterialConfig::Basic(FVec4 {0.85f, 0.35f, 0.20f, 1.0f}, 0.35f), ZHLN::Physics::Box {{1.5f, 1.5f, 1.5f}}));
    pushSpawned(addStatic(ZHLN::PrimitiveRecipe::Sphere(1.25f),
        ZHLN::Physics::Pose {.position = {3.0, 1.25, 0.0}},
        ZHLN::MaterialConfig::Basic(FVec4 {0.20f, 0.55f, 0.85f, 1.0f}, 0.20f, 0.80f), ZHLN::Physics::Sphere {1.25f}));
    pushSpawned(addStatic(ZHLN::PrimitiveRecipe::Cylinder(0.70f, 3.0f),
        ZHLN::Physics::Pose {.position = {0.0, 1.5, -4.0}},
        ZHLN::MaterialConfig::Basic(FVec4 {0.30f, 0.70f, 0.40f, 1.0f}, 0.45f),
        ZHLN::Physics::Cylinder {.halfHeight = 1.5f, .radius = 0.70f}));
    pushSpawned(addStatic(ZHLN::PrimitiveRecipe::Cone(1.10f, 2.4f),
        ZHLN::Physics::Pose {.position = {0.0, 1.2, 4.0}},
        ZHLN::MaterialConfig::Basic(FVec4 {0.90f, 0.75f, 0.20f, 1.0f}, 0.40f),
        ZHLN::Physics::Cylinder {.halfHeight = 1.2f, .radius = 0.55f}));

    entities.push_back(ents.Spawn(
        ZHLN::Components::NameComponent {.name = ZHLN::String64("SunLight")},
        ZHLN::Components::TransformComponent {.position = kSunPosition},
        ZHLN::Components::LightComponent {
            .type      = ZHLN::LightType::Sun,
            .color     = kSunColor,
            .intensity = kSunIntensity,
            .direction = FVec3(0.45f, 1.00f, 0.30f).Normalized(),
        }
    ));
    return entities;
}

struct RecoveryContext {
    ZHLN::IEngine*            engine     = nullptr;
    std::vector<ZHLN::Entity> arena      = {};
    uint32_t                  recoveries = 0;
    bool                      rebuildDue = false;
};

void OnDeviceLost(void* userdata) noexcept {
    auto* ctx = static_cast<RecoveryContext*>(userdata);
    if (ctx == nullptr) return;
    ++ctx->recoveries;
    ctx->rebuildDue = true;
}

struct LoadedAppLayerPlugin {
    // Library must outlive layer so Release() runs while plugin code is mapped.
    ZHLN::SharedLibrary                 library;
    ZHLN::COM::Ref<ZHLN::IAppLayer> layer;
};

[[nodiscard]] auto LoadOptionalRuntimePlugin(std::string_view pluginName, ZHLN::ILogger* logger) -> LoadedAppLayerPlugin {
    std::vector<std::filesystem::path> searchDirs;
    if (const auto exeDir = ZHLN::FS::Paths::ExecutableDir(); !exeDir.empty()) {
        searchDirs.push_back(exeDir);
        searchDirs.push_back(exeDir / "plugins");
        if (const auto prefix = exeDir.parent_path(); !prefix.empty() && prefix != exeDir) {
            searchDirs.push_back(prefix / "lib" / "zahlen" / "plugins");
            searchDirs.push_back(prefix / "lib64" / "zahlen" / "plugins");
            searchDirs.push_back(prefix / "lib");
            searchDirs.push_back(prefix / "lib64");
        }
    }
    if (const auto engineDir = ZHLN::SharedLibrary::RuntimeModuleDirectory(); !engineDir.empty()) {
        searchDirs.push_back(engineDir / "zahlen" / "plugins");
        searchDirs.push_back(engineDir / "lib");
        searchDirs.push_back(engineDir);
    }

    const char* const      rawEnv  = std::getenv("ZHLN_PLUGIN_PATH");
    const std::string_view envPath = (rawEnv != nullptr) ? std::string_view(rawEnv) : std::string_view {};

    std::string stem(pluginName);
    bool        usePrefix = true;
    {
        auto discoveryDirs = searchDirs;
        std::reverse(discoveryDirs.begin(), discoveryDirs.end());
        if (!envPath.empty()) {
            auto envDirs = ZHLN::SharedLibrary::SplitSearchPath(envPath);
            std::reverse(envDirs.begin(), envDirs.end());
            for (auto& dir: envDirs) {
                discoveryDirs.push_back(std::move(dir));
            }
        }
        ZHLN::Plugin::PluginManifestRegistry registry;
        if (const auto discovered = registry.Discover(std::move(discoveryDirs))) {
            if (const auto order = registry.ResolveOrder(*discovered, {std::string(pluginName)}); order && !order->empty()) {
                stem      = order->back().libraryStem;
                usePrefix = false;
            }
        }
    }

    auto opened = ZHLN::SharedLibrary::OpenPlugin(
        stem,
        ZHLN::PluginSearchOptions {
            .stemPrefix = usePrefix ? std::string_view("zahlen_plugin_") : std::string_view {},
            .envPath    = envPath,
            .searchDirs = searchDirs,
        }
    );
    if (!opened || !opened->has_value()) {
        return {};
    }
    ZHLN::SharedLibrary library = std::move((*opened)->library);
    const auto          factory = ZHLN::COM::ResolveVerifiedSymbol<&ZHLN::COM::CreateAppLayerRaw>(library);
    if (factory == nullptr) {
        ZHLN::LoggerView {logger}.Warn("Skipping optional plugin '{}': missing or incompatible ABI witness.", pluginName);
        return {};
    }
    auto created = ZHLN::CreateAppLayer(factory, nullptr);
    if (!created) {
        ZHLN::LoggerView {logger}.Warn("Skipping optional plugin '{}': {}", pluginName, created.error());
        return {};
    }
    return LoadedAppLayerPlugin {.library = std::move(library), .layer = std::move(*created)};
}

} // namespace

auto main(int argc, char* argv[]) -> int {
    ZHLN::Platform::Init();
    ZHLN::EngineConfig engineConfig {
        .physics = {.maxBodies = 1024, .maxBodyPairs = 2048, .maxContactConstraints = 2048},
        .appName = "Zahlen :: Device Lost Recovery",
    };

    auto optionsRes = ZHLN::ParseEngineConfig(std::span(argv, static_cast<size_t>(argc)), engineConfig);
    if (!optionsRes) {
        std::println(stderr, "[Sample] command line: {}", optionsRes.error());
        return EXIT_FAILURE;
    }
    if (optionsRes->helpRequested || optionsRes->versionRequested || optionsRes->graphRequested) {
        return EXIT_SUCCESS;
    }

    static ZHLN::CrashState crashState;
    ZHLN::SetupSignalHandler(crashState);
    InstallProvokeSignal();
    ZHLN::TaskSystem::Scope taskScope;

    auto engineRes = ZHLN::CreateEngine(engineConfig);
    if (!engineRes) {
        std::println(stderr, "Failed to initialize Engine: {}", engineRes.error());
        return EXIT_FAILURE;
    }

    auto engine = std::move(*engineRes);

    // Raw-engine host: install the asset services explicitly and own them
    // for the process lifetime (App does this automatically for App hosts).
    auto assetServices = ZHLN::Assets::InstallAssetServices(*engine);
    if (!assetServices) {
        std::println(stderr, "Failed to install asset services.");
        return EXIT_FAILURE;
    }

    // The host owns the mounts and the formats. The engine caches what an
    // importer registers and never sees a path -- there is nothing to hand it.
    auto hostAssets = ZHLN::Host::HostAssets::Create();
    if (!hostAssets) {
        std::println(stderr, "Failed to create the host asset context.");
        return EXIT_FAILURE;
    }

    if (!engineConfig.headless) {
        engine->WindowHost()->FocusWindow(engine->WindowHost()->PrimaryWindow());
    }
    LoadedAppLayerPlugin assetsPlugin = LoadOptionalRuntimePlugin("assets", engine->Logger());
    if (assetsPlugin.layer) {
        (void)assetsPlugin.layer->OnStart(engine.Get());
    }
    LoadedAppLayerPlugin freecam = LoadOptionalRuntimePlugin("freecam", engine->Logger());
    if (freecam.layer) {
        if (const auto started = freecam.layer->OnStart(engine.Get()); !started.HasValue()) {
            ZHLN::LoggerView {engine->Logger()}.Warn("Optional freecam plugin failed to start: {}", started.Error());
            freecam.layer = {};
            freecam.library.Close();
        }
    }

    RecoveryContext ctx {.engine = engine.Get()};
    ctx.arena = BuildArena(*engine);
    uint64_t callbackToken = 0;
    if (const auto reg = engine->Graphics()->AddDeviceLostCallback(&OnDeviceLost, &ctx); reg.HasValue()) {
        callbackToken = reg.Value();
    }

    const uint32_t autoProvokeFrame = EnvironmentU32("ZHLN_PROVOKE_DEVICE_LOST_FRAME");
    const auto     info             = engine->Graphics()->GetDeviceInfo();
    ZHLN::Log(engine->Logger(),
        "Ready (pid={}, {}, gpu={}). F9, Ctrl+\\, or kill -USR1 {} triggers RecreateGraphicsDevice.",
        ZHLN::GetPID(), engineConfig.headless ? "headless" : "windowed", std::string_view(info.gpuName), ZHLN::GetPID());
    if (autoProvokeFrame != 0) {
        ZHLN::Log(engine->Logger(), "Will RecreateGraphicsDevice on frame {}.", autoProvokeFrame);
    }

    ZHLN::Clock clock({.maxDeltaTime = 0.05f});
    bool        f9WasDown    = false;
    bool        autoProvoked = false;

    while (engine->IsRunning()) {
        const float dt = clock.Tick();
        ZHLN::CheckForCrashes(crashState, engine.Get());
        engine->ProcessEvents();

        if (engine->Actions()->KeyPressed(ZHLN::KeyCode::Escape, ZHLN::kPrimarySeat)) {
            engine->RequestClose();
            break;
        }

        const bool f9Down    = engine->Actions()->KeyDown(ZHLN::KeyCode::F9, ZHLN::kPrimarySeat);
        const bool signalNow = g_ProvokeRequested.exchange(false, std::memory_order::relaxed);
        const bool autoNow   = !autoProvoked && autoProvokeFrame != 0 && engine->CurrentFrame() >= autoProvokeFrame;
        if ((f9Down && !f9WasDown) || signalNow || autoNow) {
            ZHLN::Log(engine->Logger(), "Recreating graphics device on frame {} (gen={}).", engine->CurrentFrame(), engine->Graphics()->DeviceGeneration());
            if (auto lost = engine->Graphics()->RecreateGraphicsDevice(); !lost.HasValue()) {
                ZHLN::LoggerView{engine->Logger()}.Error("Recovery failed: {}", lost.Error());
                engine->RequestClose();
                break;
            }
            autoProvoked = autoProvoked || autoNow;
        }
        f9WasDown = f9Down;

        if (ctx.rebuildDue) {
            ctx.rebuildDue = false;
            const auto cache = engine->Services() ? engine->Services()->Query<ZHLN::ISceneResourceCache>() : ZHLN::COM::Ref<ZHLN::ISceneResourceCache> {};
            if (cache) {
                // ISceneResourceCache already re-uploaded primitives & inline materials in place.
                (void)cache->SyncDevice();
                ZHLN::Log(engine->Logger(), "Device-lost callback #{} (gen={}). Recovered arena in place via ISceneResourceCache.", ctx.recoveries, engine->Graphics()->DeviceGeneration());
            } else {
                ZHLN::Log(engine->Logger(), "Device-lost callback #{} (gen={}). Re-uploading arena.", ctx.recoveries, engine->Graphics()->DeviceGeneration());
                ctx.arena = BuildArena(*engine, ctx.arena);
            }
        }

        if (freecam.layer) {
            (void) freecam.layer->OnBeforeRender(engine.Get(), dt);
        }
        const auto result = engine->Tick(dt);
        if (!result.HasValue()) {
            ZHLN::LoggerView{engine->Logger()}.Error("frame failed: {}", result.Error());
            if (freecam.layer) {
                freecam.layer->OnStop(engine.Get());
                freecam.layer = {};
            }
            if (assetsPlugin.layer) {
                assetsPlugin.layer->OnStop(engine.Get());
                assetsPlugin.layer = {};
            }
            engine->Graphics()->RemoveDeviceLostCallback(callbackToken);
            return EXIT_FAILURE;
        }
    }

    if (freecam.layer) {
        freecam.layer->OnStop(engine.Get());
        freecam.layer = {};
    }
    if (assetsPlugin.layer) {
        assetsPlugin.layer->OnStop(engine.Get());
        assetsPlugin.layer = {};
    }
    engine->Graphics()->RemoveDeviceLostCallback(callbackToken);
    return EXIT_SUCCESS;
}
