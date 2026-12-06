// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

// Default sandbox executable. App owns CLI flags (including --frames,
// --capture, and --plugin), process setup, plugin loading, frame pacing, and
// teardown; optional fly-camera support loads dynamically when present.
#include <Zahlen/App.hpp>
#include <Zahlen/COM/IActionContext.hpp>
#include <Zahlen/COM/IAudioDevice.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/COM/ISceneResourceCache.hpp>
#include <Zahlen/COM/ISimulation.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Graphics/ResourceScope.hpp>
#include <SceneSpawn/SceneSpawn.hpp>
#include <Zahlen/Math/Angles.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/Math/Vec4.hpp>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <print>

namespace {

using ZHLN::FVec3;
using ZHLN::FVec4;

struct GameLaunchConfig {
    uint32_t cubes ZHLN_ANNOTATION(ZHLN::Description<"Initial physics boxes (0-64)"> {}, = ZHLN::CliRange<0, 64> {}, = ZHLN::CliShort<'c'> {}) = 5;
    uint32_t seed  ZHLN_ANNOTATION(ZHLN::Description<"Jitter the initial box grid reproducibly (default: 0)"> {})                              = 0;
};

struct SandboxGame {
    GameLaunchConfig&   launch;
    ZHLN::Entity        lamp {};
    ZHLN::ResourceScope fallbackScope {};
    ZHLN::MeshBuffers   fallbackBoxBuffers {};
    float               fallbackBoxRadius = 0.0f;
    ZHLN::MeshBuffers   fallbackShotBuffers {};
    float               fallbackShotRadius = 0.0f;
    float               elapsed            = 0.0f;

    void Start(ZHLN::COM::IEngine& engine) {
        fallbackScope.Reset(engine);
        fallbackBoxBuffers  = {};
        fallbackShotBuffers = {};
        auto&      reg     = *engine.Entities();
        const auto cameras = reg.EntitiesWith<ZHLN::Components::CameraComponent>();
        if (!cameras.empty()) {
            reg.Patch<ZHLN::Components::CameraComponent>(cameras.front(), [](auto& camera) {
                camera.camera.position = {0.0f, 3.0f, 11.0f};
                camera.camera.yaw      = ZHLN::DegF {-90.0f};
                camera.camera.pitch    = ZHLN::DegF {-10.0f};
            });
        }

        ZHLN::GraphicsSettings gfx      = engine.Graphics()->Settings();
        gfx.environment.ambientExposure = 3.0f;
        gfx.environment.skyZenith       = {0.08f, 0.18f, 0.34f, 1.0f};
        gfx.environment.skyHorizon      = {0.40f, 0.55f, 0.72f, 1.0f};
        engine.Graphics()->ApplySettings(gfx);

        // When the optional assets plugin is loaded, SceneSpawn deduplicates
        // primitives and inline materials via ISceneResourceCache (auto-retired
        // on Despawn/ClearScene and recovered on device reset). In core-only
        // runs without it, fallbackScope owns a single shared upload per shape.
        const auto scene = ZHLN::SceneSpawn::CtxOf(engine);
        (void)ZHLN::SceneSpawn::Static(
            scene, fallbackScope, ZHLN::COM::PrimitiveRecipe::Plane(30.0f), ZHLN::Physics::Plane {},
            ZHLN::SceneSpawn::MeshOptions {.pose = {}, .flags = ZHLN::DrawFlags::None, .buildBLAS = false},
            ZHLN::COM::MaterialConfig::Basic(ZHLN::FVec4 {0.25f, 0.29f, 0.34f, 1.0f})
        );

        const uint32_t seed   = launch.seed;
        uint32_t       random = seed;
        const auto     jitter = [&random]() -> float {
            random = random * 1664525u + 1013904223u;
            return (static_cast<float>(random >> 24) / 255.0f - 0.5f) * 0.6f;
        };
        const auto boxRecipe = ZHLN::COM::PrimitiveRecipe::Box(FVec3 {0.55f, 0.55f, 0.55f});
        if (!scene.cache && launch.cubes > 0) {
            const auto boxGeom = ZHLN::SceneSpawn::BuildGeometry(boxRecipe);
            fallbackBoxRadius  = boxGeom.BoundsRadius();
            fallbackBoxBuffers = ZHLN::SceneSpawn::Upload(scene, fallbackScope, boxGeom, false);
        }
        for (uint32_t i = 0; i < launch.cubes; ++i) {
            const float x      = (static_cast<float>(i % 8) - 2.0f) * 1.65f + (seed ? jitter() : 0.0f);
            const float z      = static_cast<float>(i / 8) * 1.65f + (seed ? jitter() : 0.0f);
            const float stripe = static_cast<float>(i % 5);
            const auto  matCfg = ZHLN::COM::MaterialConfig::Basic(FVec4 {0.35f + stripe * 0.10f, 0.6f, 0.9f - stripe * 0.10f, 1.0f});
            const auto  opts   = ZHLN::SceneSpawn::MeshOptions {.pose = {.position = {x, 2.5f + stripe * 0.35f, z}}};
            if (scene.cache) {
                (void)ZHLN::SceneSpawn::Dynamic(scene, boxRecipe, ZHLN::Physics::Box {FVec3 {0.55f, 0.55f, 0.55f}}, opts, matCfg);
            } else {
                const auto mat = ZHLN::SceneSpawn::EnsureMaterial(scene, fallbackScope, matCfg);
                (void)ZHLN::SceneSpawn::Dynamic(
                    scene, fallbackBoxBuffers, fallbackBoxRadius, ZHLN::Physics::Box {FVec3 {0.55f, 0.55f, 0.55f}}, opts, mat
                );
            }
        }

        reg.Spawn(
            ZHLN::Components::SunTagComponent {}, ZHLN::Components::LightComponent {
                                                      .type        = ZHLN::LightType::Sun,
                                                      .color       = FVec3 {1.0f, 0.95f, 0.85f},
                                                      .intensity   = 32.0f,
                                                      .direction   = FVec3 {0.45f, 1.0f, 0.30f}.Normalized(),
                                                      .castsShadow = true,
                                                  }
        );
        lamp = reg.Spawn(
            ZHLN::Components::TransformComponent {.position = FVec3 {3.0f, 4.0f, 0.0f}}, ZHLN::Components::LightComponent {
                                                                                             .type      = ZHLN::LightType::Point,
                                                                                             .color     = FVec3 {0.30f, 0.65f, 1.0f},
                                                                                             .intensity = 180.0f,
                                                                                             .radius    = 0.35f,
                                                                                             .range     = 18.0f,
                                                                                         }
        );
        std::println(stderr, "[Sandbox] F: launch a cube | R: reset view | Esc: quit. With freecam plugin: WASD fly, RMB look, Shift sprint.");
    }

    void Tick(ZHLN::COM::IEngine& engine, float dt) {
        auto& reg = *engine.Entities();
        elapsed += dt;
        if (lamp != ZHLN::Entity {} && reg.IsAlive(lamp)) {
            reg.Patch<ZHLN::Components::TransformComponent>(lamp, [&](auto& transform) {
                transform.position = {3.0f * std::cos(elapsed), 4.0f, 3.0f * std::sin(elapsed)};
            });
        }

        const auto& input = *engine.Actions();
        if (input.KeyPressed(ZHLN::KeyCode::Escape, ZHLN::kPrimarySeat)) {
            engine.RequestClose();
            return;
        }
        const auto camera = reg.GetSingleton<ZHLN::Components::CameraComponent>();
        if (!camera) {
            return;
        }
        if (input.KeyPressed(ZHLN::KeyCode::R, ZHLN::kPrimarySeat)) {
            const auto cameras = reg.EntitiesWith<ZHLN::Components::CameraComponent>();
            if (!cameras.empty()) {
                reg.Patch<ZHLN::Components::CameraComponent>(cameras.front(), [](auto& cc) {
                    cc.camera.position = {0.0f, 3.0f, 11.0f};
                    cc.camera.yaw      = ZHLN::DegF {-90.0f};
                    cc.camera.pitch    = ZHLN::DegF {-10.0f};
                });
            }
        }
        // F rather than E: the optional freecam plugin uses E to fly up.
        if (!input.KeyPressed(ZHLN::KeyCode::F, ZHLN::kPrimarySeat)) {
            return;
        }

        const auto& cam     = camera->camera;
        const float yaw     = cam.yaw.ToRadians().value;
        const float pitch   = cam.pitch.ToRadians().value;
        const FVec3 forward = FVec3 {std::cos(yaw) * std::cos(pitch), std::sin(pitch), std::sin(yaw) * std::cos(pitch)}.Normalized();
        const auto  scene      = ZHLN::SceneSpawn::CtxOf(engine);
        const auto  shotRecipe = ZHLN::COM::PrimitiveRecipe::Box(FVec3 {0.30f, 0.30f, 0.30f});
        const auto  shotOpts   = ZHLN::SceneSpawn::MeshOptions {.pose = {.position = (cam.position + forward * 2.0f).Cast<double>()}};
        const auto  shotMatCfg = ZHLN::COM::MaterialConfig::Basic(FVec4 {1.0f, 0.75f, 0.28f, 1.0f});
        ZHLN::Entity cube {};
        if (scene.cache) {
            cube = ZHLN::SceneSpawn::Dynamic(scene, shotRecipe, ZHLN::Physics::Box {FVec3 {0.30f, 0.30f, 0.30f}}, shotOpts, shotMatCfg);
        } else {
            if (!fallbackShotBuffers.Valid() || !fallbackScope.MatchesDevice()) {
                if (!fallbackScope.MatchesDevice()) {
                    fallbackScope.Reset(engine);
                    fallbackBoxBuffers = {};
                }
                const auto shotGeom = ZHLN::SceneSpawn::BuildGeometry(shotRecipe);
                fallbackShotRadius  = shotGeom.BoundsRadius();
                fallbackShotBuffers = ZHLN::SceneSpawn::Upload(scene, fallbackScope, shotGeom, false);
            }
            const auto mat = ZHLN::SceneSpawn::EnsureMaterial(scene, fallbackScope, shotMatCfg);
            cube = ZHLN::SceneSpawn::Dynamic(scene, fallbackShotBuffers, fallbackShotRadius, ZHLN::Physics::Box {FVec3 {0.30f, 0.30f, 0.30f}}, shotOpts, mat);
        }
        if (cube.IsValid()) {
            if (const auto* body = engine.Entities()->Get<ZHLN::Components::DynamicBodyComponent>(cube)) {
                engine.Simulation()->AddImpulse(body->bodyID, forward * 12.0f);
            }
        }
        if (engine.Audio()->Initialized()) {
            engine.Audio()->PostEvent(
                ZHLN::AudioEvent {
                    .type     = ZHLN::AudioEventType::ProceduralBeep,
                    .volume   = 0.22f,
                    .param1   = 620.0f,
                    .duration = 0.10f,
                }
            );
        }
    }

    void Stop(ZHLN::COM::IEngine&) {
        fallbackScope.Reset();
        fallbackBoxBuffers  = {};
        fallbackShotBuffers = {};
        lamp                = ZHLN::Entity {};
    }
};

} // namespace

int main(int argc, char* argv[]) {
    GameLaunchConfig launch;
    return ZHLN::App()
        .Title("Zahlen Sandbox")
        .WithConfig(launch)
        .AddLayer(SandboxGame {.launch = launch})
        .LoadPlugin("assets", nullptr, false)
        .LoadPlugin("freecam", nullptr, false)
        .Main(argc, argv);
}
