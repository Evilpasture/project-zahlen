// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

// Fetch one .glb through ZHLN::CDN::Manager, upload through GLTFAssets, fly with FreeCam.

#include <Animation/AnimationSystem.hpp>
#include <Animation/Animator.hpp>
#include <App/App.hpp>
#include <CDN/CDN.hpp>
#include <FreeCam/FreeCam.hpp>
#include <RemoteAsset/DiskCache.hpp>
#include <Zahlen/COM/IActionContext.hpp>
#include <Zahlen/COM/IAssetFileProvider.hpp>
#include <Zahlen/COM/IAssetLibrary.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/COM/IServiceRegistry.hpp>
#include <Zahlen/Core/String.hpp>
#include <Zahlen/ECS/Entity.hpp>
#include <Zahlen/ECS/Systems.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/Log.hpp>
#include <Zahlen/Math/Angles.hpp>
#include <Zahlen/Math/Camera.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include <Zahlen/Math/Quat.hpp>
#include <Zahlen/Math/Transform.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <glTF/GLTFAssets.hpp>
#include <glTF/GLTFDocument.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <expected>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using ZHLN::FVec3;

inline constexpr std::string_view kBaseURL = "https://pub-59179c82c36c49338ceec8b7926c93cd.r2.dev";
inline constexpr std::string_view kAsset   = "MD_Map_Lights.glb";
inline constexpr uint32_t         kTimeout = 180;

struct CDNMapLayer {
    ZHLN::App*                app = nullptr;
    ZHLN::GLTF::Asset         asset {};
    std::vector<ZHLN::Entity> instances;

    [[nodiscard]] auto Start(ZHLN::IEngine& engine) -> std::expected<void, ZHLN::AppFailure> {
        ZHLN::IAssetFileProvider* files = app->Files();
        if (files == nullptr) {
            return std::unexpected(ZHLN::AppFailure(ZHLN::AppError::AssetContextFailed));
        }

        ZHLN::CDN::Config config {
            .baseURL        = kBaseURL,
            .timeoutSeconds = kTimeout,
        };
        auto cdn = ZHLN::CDN::Manager::Create(config);
        if (!cdn) {
            ZHLN::Log<ZHLN::LogSeverity::Error>("CDN::Manager::Create failed: {}", cdn.error());
            return std::unexpected(ZHLN::AppFailure(ZHLN::AppError::SceneInitFailed));
        }

        ZHLN::Log(engine.Logger(), "Fetching {}/{}", kBaseURL, kAsset);
        auto bytes = cdn->Load(kAsset, ZHLN::Remote::Validators::IsGLB);
        if (!bytes) {
            ZHLN::Log<ZHLN::LogSeverity::Error>("Load failed: {}", bytes.error());
            return std::unexpected(ZHLN::AppFailure(ZHLN::AppError::SceneInitFailed));
        }
        ZHLN::Log(engine.Logger(), "{} KiB", bytes->size() / 1024U);

        auto doc = ZHLN::GLTF::Decode(std::span<const uint8_t>(*bytes), kAsset, {}, files);
        if (!doc) {
            ZHLN::Log<ZHLN::LogSeverity::Error>("glTF decode failed for '{}': {}", kAsset, doc.error());
            return std::unexpected(ZHLN::AppFailure(ZHLN::AppError::SceneInitFailed));
        }
        auto assets   = engine.Services()->Query<ZHLN::IAssetLibrary>();
        auto uploaded = ZHLN::GLTF::Upload(*assets, *engine.Graphics(), engine.Simulation(), *doc);
        if (!uploaded) {
            ZHLN::Log<ZHLN::LogSeverity::Error>("glTF upload failed for '{}': {}", kAsset, uploaded.error());
            return std::unexpected(ZHLN::AppFailure(ZHLN::AppError::SceneInitFailed));
        }
        asset = std::move(*uploaded);

        instances = assets->Instantiate(
            asset.hash,
            !doc->animations.empty() ? ZHLN::PrefabSpawnFlags::Animate : ZHLN::PrefabSpawnFlags::None
        );
        const auto written = static_cast<uint32_t>(instances.size());
        if (!doc->animations.empty() && !instances.empty()) {
            engine.Entities()->Attach(instances.front(), ZHLN::Animation::AnimatorComponent {.prefabAsset = asset.hash, .currentTrackIdx = 0, .currentLoop = true});
        }
        ZHLN::Log(engine.Logger(), "Spawned {} instance(s), {} part(s).", written, doc->parts.size());
        *doc = {};

        FVec3 boundsMin {-1.0f, -1.0f, -1.0f};
        FVec3 boundsMax {1.0f, 1.0f, 1.0f};
        if (const auto b = assets->GetPrefabBounds(asset.hash); b.HasValue() && b.Value().hasParts) {
            boundsMin = b.Value().min;
            boundsMax = b.Value().max;
        }
        const FVec3 center    = (boundsMin + boundsMax) * 0.5f;
        const float radius    = std::max((boundsMax - boundsMin).Length() * 0.5f, 1.0f);
        const float moveSpeed = std::clamp(radius * 0.35f, 8.0f, 400.0f);
        ZHLN::FreeCam::Attach(*engine.Entities(), moveSpeed);
        if (auto* actions = engine.Actions()) {
            actions->ConfigureMap<ZHLN::FreeCam::Input>();
        }
        ZHLN::Log(engine.Logger(), "Bounds centre ({:.1f}, {:.1f}, {:.1f}), radius {:.1f} m.", center.x, center.y, center.z, radius);

        auto&                  entities = *engine.Entities();
        ZHLN::GraphicsSettings gfx      = engine.Graphics()->Settings();
        gfx.post.exposure               = 0.12f;
        gfx.post.tonemapper             = 1;
        gfx.environment.ambientExposure = 2.0f;
        gfx.shadows.width               = std::clamp(radius * 8.0f, 32.0f, 4000.0f);
        gfx.shadows.resolution          = 2048;
        engine.Graphics()->ApplySettings(gfx);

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
            const FVec3 eye = center + FVec3(radius * 0.9f, std::max(radius * 0.35f, 8.0f), radius * 0.9f);
            entities.Patch<ZHLN::Components::CameraComponent>(camera, [&](auto& cc) {
                cc.position = eye;
                cc.LookAt(center);
                cc.nearZ    = std::clamp(radius * 0.002f, 0.05f, 2.0f);
                cc.farZ     = std::max(radius * 12.0f, 200.0f);
            });
        }
        return {};
    }

    void Tick(ZHLN::IEngine& engine, float) {
        if (engine.Actions()->KeyPressed(ZHLN::KeyCode::Escape)) {
            engine.RequestClose();
            return;
        }
        ZHLN::FreeCam::Seed(*engine.Entities());
    }

    void Stop(ZHLN::IEngine& engine) {
        for (ZHLN::Entity e: instances) {
            if (engine.Entities()->IsAlive(e)) engine.Entities()->Despawn(e);
        }
        instances.clear();
        if (asset.ownsResources) {
            for (ZHLN::TextureID tex: asset.textures) {
                if (tex != ZHLN::TextureID {}) engine.Graphics()->UnloadTexture(tex);
            }
        }
    }
};

} // namespace

auto main(int argc, char* argv[]) -> int {
    ZHLN::App app(ZHLN::EngineConfig {
        .physics = {.maxBodies = 4096, .maxBodyPairs = 8192, .maxContactConstraints = 8192},
        .appName = "Zahlen :: CDN Map",
    });
    return app.LoadPlugin("assets")
        .AddSystem<&ZHLN::FreeCam::UpdateSystem>(ZHLN::System::Stage::Render, ZHLN::System::Placement::Before, "CameraSystem")
        .AddLayer(CDNMapLayer {.app = &app})
        .AddLayer(ZHLN::Animation::Layer {})
        .Main(argc, argv);
}
