// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

// Exercises synchronous graphics device recreation with virtualized GPU resource handles over COM.

#include "PrimitiveEntity.hpp"
#include <App/App.hpp>
#include <Signal/SignalManager.hpp>
#include <Zahlen/COM/IActionContext.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/COM/ISceneResourceCache.hpp>
#include <Zahlen/COM/IServiceRegistry.hpp>
#include <Zahlen/COM/LoggerView.hpp>
#include <Zahlen/Core/Platform.hpp>
#include <Zahlen/Core/Reflection/Annotations.hpp>
#include <Zahlen/Core/String.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/Input/Input.hpp>
#include <Zahlen/Log.hpp>
#include <Zahlen/Math/Camera.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/Math/Vec4.hpp>
#include <Zahlen/Physics/PhysicsShapes.hpp>
#include <Zahlen/Physics/PhysicsValues.hpp>

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <string_view>
#include <utility>
#include <vector>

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

[[nodiscard]] auto BuildArena(ZHLN::IEngine& engine) -> std::vector<ZHLN::Entity> {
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

struct DeviceLostLayer {
    const ZHLN::App*          app = nullptr;
    std::vector<ZHLN::Entity> arena;
    uint32_t                  autoProvokeFrame = 0;
    bool                      f9WasDown        = false;
    bool                      autoProvoked     = false;
    uint32_t                  recoveries       = 0;

    void Start(ZHLN::IEngine& engine) {
        InstallProvokeSignal();
        arena            = BuildArena(engine);
        autoProvokeFrame = EnvironmentU32("ZHLN_PROVOKE_DEVICE_LOST_FRAME");
        const auto info  = engine.Graphics()->GetDeviceInfo();
        ZHLN::Log(
            engine.Logger(),
            "Ready (pid={}, {}, gpu={}). F9, Ctrl+\\, or kill -USR1 {} triggers RecreateGraphicsDevice.",
            ZHLN::GetPID(), app->Headless() ? "headless" : "windowed", std::string_view(info.gpuName), ZHLN::GetPID()
        );
        if (autoProvokeFrame != 0) {
            ZHLN::Log(engine.Logger(), "Will RecreateGraphicsDevice on frame {}.", autoProvokeFrame);
        }
    }

    [[nodiscard]] auto Tick(ZHLN::IEngine& engine, float) -> std::expected<void, ZHLN::AppFailure> {
        if (engine.Actions()->KeyPressed(ZHLN::KeyCode::Escape)) {
            engine.RequestClose();
            return {};
        }

        const bool f9Down    = engine.Actions()->KeyDown(ZHLN::KeyCode::F9);
        const bool signalNow = g_ProvokeRequested.exchange(false, std::memory_order::relaxed);
        const bool autoNow   = !autoProvoked && autoProvokeFrame != 0 && engine.CurrentFrame() >= autoProvokeFrame;
        if ((f9Down && !f9WasDown) || signalNow || autoNow) {
            ZHLN::Log(engine.Logger(), "Recreating graphics device on frame {} (gen={}).", engine.CurrentFrame(), engine.Graphics()->DeviceGeneration());
            std::vector<std::pair<ZHLN::Entity, ZHLN::Components::MeshComponent>> before;
            auto&                                                                 ents = *engine.Entities();
            for (const ZHLN::Entity entity: arena) {
                if (const auto* mesh = ents.Get<ZHLN::Components::MeshComponent>(entity)) {
                    before.emplace_back(entity, *mesh);
                }
            }
            if (auto lost = engine.Graphics()->RecreateGraphicsDevice(); !lost.HasValue()) {
                ZHLN::LoggerView {engine.Logger()}.Error("Recovery failed: {}", lost.Error());
                engine.RequestClose();
                return std::unexpected(ZHLN::AppFailure::From(ZHLN::AppError::DeviceLost, lost.Error()));
            }
            ++recoveries;
            size_t intact = 0;
            for (const auto& [entity, prev]: before) {
                const auto* cur = ents.Get<ZHLN::Components::MeshComponent>(entity);
                if (cur != nullptr && cur->buffers == prev.buffers && cur->materialAsset == prev.materialAsset &&
                    engine.Graphics()->GetMaterial(cur->materialAsset).HasValue()) {
                    ++intact;
                }
            }
            ZHLN::Log(
                engine.Logger(),
                "Recovery #{} complete (gen={}): {}/{} arena mesh/material handles survived automatically.",
                recoveries, engine.Graphics()->DeviceGeneration(), intact, before.size()
            );
            autoProvoked = autoProvoked || autoNow;
        }
        f9WasDown = f9Down;
        return {};
    }
};

} // namespace

auto main(int argc, char* argv[]) -> int {
    ZHLN::App app(ZHLN::EngineConfig {
        .physics = {.maxBodies = 1024, .maxBodyPairs = 2048, .maxContactConstraints = 2048},
        .appName = "Zahlen :: Device Lost Recovery",
    });
    return app.LoadPlugin("assets")
        .LoadPlugin("freecam", nullptr, false)
        .AddLayer(DeviceLostLayer {.app = &app})
        .Main(argc, argv);
}
