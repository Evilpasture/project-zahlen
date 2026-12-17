// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

// Default sandbox executable. App owns CLI flags (including --frames,
// --capture, and --plugin), process setup, plugin loading, frame pacing, and
// teardown; optional fly-camera support loads dynamically when present.
#include <App/App.hpp>
#include <App/Spawn.hpp>
#include <CommandLine/CommandLine.hpp>
#include <Zahlen/COM/IActionContext.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/ECS/PrimaryCamera.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/Math/Angles.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/Math/Vec4.hpp>
#include <Zahlen/Physics/PhysicsValues.hpp>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <print>
#include <string_view>

namespace {

using ZHLN::FVec3;
using ZHLN::FVec4;

struct SandboxInput {
    static constexpr std::string_view kActionMap = "sandbox";

    ZHLN::ActionState quit ZHLN_ANNOTATION(ZHLN::Bind<ZHLN::InputBinding::Key(ZHLN::KeyCode::Escape)> {}) {};
    ZHLN::ActionState resetCamera ZHLN_ANNOTATION(ZHLN::Bind<ZHLN::InputBinding::Key(ZHLN::KeyCode::R)> {}) {};
    ZHLN::ActionState launchCube ZHLN_ANNOTATION(ZHLN::Bind<ZHLN::InputBinding::Key(ZHLN::KeyCode::F)> {}) {};
};

struct GameLaunchConfig {
    uint32_t cubes ZHLN_ANNOTATION(ZHLN::Description<"Initial physics boxes (0-64)"> {}, = ZHLN::CLI::Range<0, 64> {}, = ZHLN::CLI::Short<'c'> {}) = 5;
    uint32_t seed  ZHLN_ANNOTATION(ZHLN::Description<"Jitter the initial box grid reproducibly (default: 0)"> {})                              = 0;
};

struct SandboxGame {
    GameLaunchConfig& launch;
    ZHLN::Entity      lamp {};
    float             elapsed = 0.0f;

    void Start(ZHLN::IEngine& engine) {
        if (auto* actions = engine.Actions()) {
            actions->ConfigureMap<SandboxInput>();
        }
        auto&      reg     = *engine.Entities();
        if (auto* camera = ZHLN::PrimaryCamera(reg)) {
            camera->SetPose({0.0f, 3.0f, 11.0f}, ZHLN::DegF {-90.0f}, ZHLN::DegF {-10.0f});
        }

        ZHLN::GraphicsSettings gfx      = engine.Graphics()->Settings();
        gfx.environment.ambientExposure = 3.0f;
        gfx.environment.skyZenith       = {0.08f, 0.18f, 0.34f, 1.0f};
        gfx.environment.skyHorizon      = {0.40f, 0.55f, 0.72f, 1.0f};
        engine.Graphics()->ApplySettings(gfx);

        ZHLN::SpawnPlane(engine, 30.0f, {}, ZHLN::MaterialConfig::Basic(ZHLN::FVec4 {0.25f, 0.29f, 0.34f, 1.0f}));

        const uint32_t seed   = launch.seed;
        uint32_t       random = seed;
        const auto     jitter = [&random]() -> float {
            random = random * 1664525u + 1013904223u;
            return (static_cast<float>(random >> 24) / 255.0f - 0.5f) * 0.6f;
        };
        const auto boxRecipe = ZHLN::PrimitiveRecipe::Box(FVec3 {0.55f, 0.55f, 0.55f});
        for (uint32_t i = 0; i < launch.cubes; ++i) {
            const float x      = (static_cast<float>(i % 8) - 2.0f) * 1.65f + (seed ? jitter() : 0.0f);
            const float z      = static_cast<float>(i / 8) * 1.65f + (seed ? jitter() : 0.0f);
            const float stripe = static_cast<float>(i % 5);
            ZHLN::SpawnBox(
                engine, boxRecipe.halfExtents,
                ZHLN::Physics::Pose {.position = {static_cast<double>(x), 2.5 + static_cast<double>(stripe) * 0.35, static_cast<double>(z)}},
                ZHLN::MaterialConfig::Basic(FVec4 {0.35f + stripe * 0.10f, 0.6f, 0.9f - stripe * 0.10f, 1.0f}), ZHLN::SpawnBody::Dynamic
            );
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

    void Tick(ZHLN::IEngine& engine, float dt) {
        auto& reg = *engine.Entities();
        elapsed += dt;
        if (lamp != ZHLN::Entity {} && reg.IsAlive(lamp)) {
            reg.Patch<ZHLN::Components::TransformComponent>(lamp, [&](auto& transform) {
                transform.position = {3.0f * std::cos(elapsed), 4.0f, 3.0f * std::sin(elapsed)};
            });
        }

        const auto in = engine.Actions()->Read<SandboxInput>();
        if (in.quit.Pressed()) {
            engine.RequestClose();
            return;
        }
        auto* camera = ZHLN::PrimaryCamera(reg);
        if (!camera) {
            return;
        }
        if (in.resetCamera.Pressed()) {
            camera->SetPose({0.0f, 3.0f, 11.0f}, ZHLN::DegF {-90.0f}, ZHLN::DegF {-10.0f});
        }
        if (!in.launchCube.Pressed()) {
            return;
        }

        const auto& cam     = *camera;
        const FVec3 forward = cam.Forward();
        // Deferred spawning: the cube is born moving via DynamicMotion,
        // so there is no pending-impulse bookkeeping to keep.
        ZHLN::SpawnBox(
            engine, FVec3 {0.30f, 0.30f, 0.30f}, ZHLN::Physics::Pose {.position = (cam.position + forward * 2.0f).Cast<double>()},
            ZHLN::MaterialConfig::Basic(FVec4 {1.0f, 0.75f, 0.28f, 1.0f}), ZHLN::SpawnBody::Dynamic, ZHLN::Physics::DynamicMotion {.velocity = forward * 12.0f}
        );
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

    void Stop(ZHLN::IEngine&) {
        lamp = ZHLN::Entity {};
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
