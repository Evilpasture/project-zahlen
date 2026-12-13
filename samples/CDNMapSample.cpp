// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

// Fetch one .glb through ZHLN::CDN::Manager, upload through GLTFAssets, fly with FreeCam.

#include <Animation/Context.hpp>
#include <print>
#include <cstdio>
#include <Animation/AnimationSystem.hpp>
#include <Animation/Animator.hpp>
#include <CDN/CDN.hpp>
#include <FreeCam/FreeCam.hpp>
#include <RemoteAsset/DiskCache.hpp>
#include <Signal/CrashHandler.hpp>
#include <Assets/AssetLibrary.hpp>
#include <Assets/AssetServices.hpp>
#include <Assets/SceneResourceCache.hpp>
#include <Zahlen/COM/EngineFactory.hpp>
#include <Zahlen/COM/IActionContext.hpp>
#include <Zahlen/COM/IAssetLibrary.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IServiceRegistry.hpp>
#include <Zahlen/COM/IWindowHost.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <App/ConfigCli.hpp>
#include <Zahlen/Core/Platform.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/ECS/Entity.hpp>
#include <Zahlen/Engine/Clock.hpp>
#include <Zahlen/ECS/ScopedSystem.hpp>
#include <Zahlen/ECS/Systems.hpp>
#include <App/HostAssets.hpp>
#include <Zahlen/Log.hpp>
#include <Zahlen/Math/Angles.hpp>
#include <Zahlen/Math/Camera.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include <Zahlen/Math/Quat.hpp>
#include <Zahlen/Math/Transform.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/Threading/TaskSystem.hpp>
#include <Zahlen/COM/ILogger.hpp>
#include <glTF/GLTFAssets.hpp>
#include <glTF/GLTFDocument.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using ZHLN::FVec3;

inline constexpr std::string_view kBaseURL = "https://pub-59179c82c36c49338ceec8b7926c93cd.r2.dev";
inline constexpr std::string_view kAsset   = "MD_Map_Lights.glb";
inline constexpr uint32_t         kTimeout = 180;

} // namespace

auto main(int argc, char* argv[]) -> int {
    ZHLN::Platform::Init();
    ZHLN::EngineConfig engineConfig {
        .physics = {.maxBodies = 4096, .maxBodyPairs = 8192, .maxContactConstraints = 8192},
        .appName = "Zahlen :: CDN Map",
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

    ZHLN::CDN::Config config {
        .baseURL        = kBaseURL,
        .timeoutSeconds = kTimeout,
    };
    auto cdn = ZHLN::CDN::Manager::Create(config);
    if (!cdn) {
        ZHLN::Log<ZHLN::LogSeverity::Error>("CDN::Manager::Create failed: {}", cdn.error());
        return EXIT_FAILURE;
    }

    ZHLN::Log(engine->Logger(), "Fetching {}/{}", kBaseURL, kAsset);
    auto bytes = cdn->Load(kAsset, ZHLN::Remote::Validators::IsGLB);
    if (!bytes) {
        ZHLN::Log<ZHLN::LogSeverity::Error>("Load failed: {}", bytes.error());
        return EXIT_FAILURE;
    }
    ZHLN::Log(engine->Logger(), "{} KiB", bytes->size() / 1024U);

    auto doc = ZHLN::GLTF::Decode(std::span<const uint8_t>(*bytes), kAsset, {}, hostAssets->Files());
    if (!doc) {
        ZHLN::Log<ZHLN::LogSeverity::Error>("glTF decode failed for '{}': {}", kAsset, doc.error());
        return EXIT_FAILURE;
    }
    auto asset = ZHLN::GLTF::Upload(*engine->Services()->Query<ZHLN::IAssetLibrary>(), *engine->Graphics(), engine->Simulation(), *doc);
    if (!asset) {
        ZHLN::Log<ZHLN::LogSeverity::Error>("glTF upload failed for '{}': {}", kAsset, asset.error());
        return EXIT_FAILURE;
    }

    const std::vector<ZHLN::Entity> instances = engine->Services()->Query<ZHLN::IAssetLibrary>()->Instantiate(
        asset->hash,
        !doc->animations.empty() ? ZHLN::PrefabSpawnFlags::Animate : ZHLN::PrefabSpawnFlags::None
    );
    const auto written = static_cast<uint32_t>(instances.size());
    if (!doc->animations.empty() && !instances.empty()) {
        engine->Entities()->Attach(instances.front(), ZHLN::Animation::AnimatorComponent {.prefabAsset = ZHLN::AssetID {asset->hash}, .currentTrackIdx = 0, .currentLoop = true});
    }
    ZHLN::Log(engine->Logger(), "Spawned {} instance(s), {} part(s).", written, doc->parts.size());

    FVec3 boundsMin {-1.0f, -1.0f, -1.0f};
    FVec3 boundsMax {1.0f, 1.0f, 1.0f};
    if (const auto b = engine->Services()->Query<ZHLN::IAssetLibrary>()->GetPrefabBounds(asset->hash); b.HasValue() && b.Value().hasParts) { boundsMin = b.Value().min; boundsMax = b.Value().max; }
    const FVec3 center    = (boundsMin + boundsMax) * 0.5f;
    const float radius    = std::max((boundsMax - boundsMin).Length() * 0.5f, 1.0f);
    const float moveSpeed = std::clamp(radius * 0.35f, 8.0f, 400.0f);
    ZHLN::FreeCam::Attach(*engine->Entities(), moveSpeed);
    ZHLN::Log(engine->Logger(), "Bounds centre ({:.1f}, {:.1f}, {:.1f}), radius {:.1f} m.", center.x, center.y, center.z, radius);

    // FreeCam is a signature-driven Render-graph system now: register it once
    // and keep the guard alive until after the last frame. Seed() is the only
    // host-side camera operation left (it attaches the boot camera's tag).
    ZHLN::ScopedSystem freeCamSystem {};
    {
        auto* scheduler = engine->Scheduler();
        if (scheduler == nullptr) {
            ZHLN::Log<ZHLN::LogSeverity::Error>("Engine scheduler unavailable.");
            return EXIT_FAILURE;
        }
        auto registered = ZHLN::AddSystem<&ZHLN::FreeCam::UpdateSystem>(
            *scheduler, ZHLN::System::Stage::Render, ZHLN::System::Placement::Before, "CameraSystem");
        if (!registered.has_value()) {
            ZHLN::Log<ZHLN::LogSeverity::Error>("Failed to register the free-camera system.");
            return EXIT_FAILURE;
        }
        freeCamSystem = std::move(registered.value());
    }

    {
        auto& entities = *engine->Entities();
        ZHLN::GraphicsSettings gfx      = engine->Graphics()->Settings();
        gfx.post.exposure               = 0.12f;
        gfx.post.tonemapper             = 1;
        gfx.environment.ambientExposure = 2.0f;
        gfx.shadows.width               = std::clamp(radius * 8.0f, 32.0f, 4000.0f);
        gfx.shadows.resolution          = 2048;
        engine->Graphics()->ApplySettings(gfx);

        const FVec3        sunPos = center + FVec3(radius * 4.0f, radius * 8.0f, radius * 3.0f);
        const ZHLN::Mat4x4 world  = ZHLN::ComposeTransform(sunPos, ZHLN::Quat::Identity(), FVec3::One());
        entities.Spawn(
            ZHLN::Components::NameComponent {.name = ZHLN::String64("MapSun")},
            ZHLN::Components::TransformComponent {.position = sunPos, .rotation = ZHLN::Quat::Identity(), .scale = FVec3::One()},
            ZHLN::Components::WorldTransformComponent {.world = world, .previous = world},
            ZHLN::Components::LightComponent {
                .type      = ZHLN::LightType::Sun,
                .color     = FVec3(1.00f, 0.97f, 0.92f),
                .intensity = 12.0f,
                .direction = FVec3(0.35f, 1.00f, 0.25f).Normalized(),
            }
        );

        const ZHLN::Entity camera = entities.UniqueEntity<ZHLN::Components::MainCameraTagComponent>();
        if (camera != ZHLN::Entity {}) {
            const FVec3 eye   = center + FVec3(radius * 0.9f, std::max(radius * 0.35f, 8.0f), radius * 0.9f);
            const FVec3 dir   = (center - eye).Normalized();
            const float yaw   = ZHLN::RadF {std::atan2(dir.z, dir.x)}.ToDegrees().value;
            const float pitch = ZHLN::RadF {std::asin(std::clamp(dir.y, -0.99f, 0.99f))}.ToDegrees().value;
            entities.Patch<ZHLN::Components::CameraComponent>(camera, [&](auto& cc) {
                cc.camera.position = eye;
                cc.camera.yaw      = ZHLN::DegF{yaw};
                cc.camera.pitch    = ZHLN::DegF{pitch};
                cc.camera.nearZ    = std::clamp(radius * 0.002f, 0.05f, 2.0f);
                cc.camera.farZ     = std::max(radius * 12.0f, 200.0f);
            });
        }
    }

    ZHLN::Animation::Context animCtx {};
    uint64_t lastGeneration = engine->Graphics()->DeviceGeneration();
    ZHLN::Clock clock({.maxDeltaTime = 0.05f});
    while (engine->IsRunning()) {
        ZHLN::CheckForCrashes(crashState, engine.Get());
        engine->ProcessEvents();
        if (engine->Actions()->KeyPressed(ZHLN::KeyCode::Escape, ZHLN::kPrimarySeat)) {
            engine->RequestClose();
            break;
        }
        if (engine->Graphics()->DeviceGeneration() != lastGeneration) {
            if (ZHLN::GLTF::RebuildGPUResources(*engine, *doc, *asset)) {
                lastGeneration = engine->Graphics()->DeviceGeneration();
            }
        }
        const float dt = clock.Tick();
        ZHLN::Animation::Step(*engine, animCtx, dt);
        ZHLN::FreeCam::Seed(*engine->Entities());

        const auto result = engine->Tick(dt);
        if (!result.HasValue()) {
            ZHLN::Log<ZHLN::LogSeverity::Error>("frame failed: {}", result.Error());
            break;
        }
    }

    for (ZHLN::Entity e : instances) {
        if (engine->Entities()->IsAlive(e)) engine->Entities()->Despawn(e);
    }
    if (asset->ownsResources) {
        for (ZHLN::TextureID tex : asset->textures) {
            if (tex != ZHLN::TextureID {}) engine->Graphics()->UnloadTexture(tex);
        }
    }
    return EXIT_SUCCESS;
}
