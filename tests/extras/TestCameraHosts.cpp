// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#include <Camera/TargetCamera.hpp>
#include <FreeCam/FreeCam.hpp>
#include <TestsFramework.hpp>
#include <Zahlen/App.hpp>
#include <Zahlen/COM/EngineFactory.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/ECS/Components.hpp>
#include <Zahlen/Math/Angles.hpp>
#include <Zahlen/Math/Camera.hpp>
#include <Zahlen/Math/Quat.hpp>
#include <cmath>
#include <limits>

namespace {
using namespace ZHLN;
using Test::ExpectEq;
using Test::ExpectTrue;
auto CameraEngine() {
    return COM::CreateEngine(
        COM::InChain(
            COM::AppConfig {.appName = String64("Camera hosts"), .logLevel = LogLevel::Quiet},
            COM::WindowConfig {.width = 160, .height = 120, .vsync = false, .headless = true},
            COM::RenderConfig {.validationMode = ValidationMode::Off}
        )
    );
}
struct CameraHostsSuite {
    struct Tests {
        std::expected<void, ErrorCode> freecam_normalized_movement_sprint_capture_and_pause() {
            Camera cam;
            cam.position = FVec3::Zero();
            cam.yaw      = DegF {0};
            cam.pitch    = DegF {0};
            FreeCam::Component knobs {.speed = 4.0f};
            FreeCam::InputSnapshot    input {.movement = {1, 1, 1}, .look = {20, 900}, .sprint = true};
            FreeCam::Drive(cam, knobs, input, 0.5f);
            ExpectTrue(std::abs(cam.position.Length() - 6.0f) < 1e-5f);
            ExpectEq(cam.pitch.value, 0.0f); // RMB required
            input.lookButton = true;
            FreeCam::Drive(cam, knobs, input, 0.1f);
            ExpectEq(cam.pitch.value, -89.0f);
            const auto position = cam.position;
            const auto yaw      = cam.yaw;
            FreeCam::Drive(cam, knobs, input, 0.0f);
            FreeCam::Drive(cam, knobs, input, -1.0f);
            FreeCam::Drive(cam, knobs, input, std::numeric_limits<float>::quiet_NaN());
            ExpectEq(cam.position, position);
            ExpectEq(cam.yaw.value, yaw.value);
            knobs.enabled = false;
            FreeCam::Drive(cam, knobs, input, 0.1f);
            ExpectEq(cam.position, position);
            knobs.enabled            = true;
            knobs.lookRequiresButton = false;
            input.lookButton         = false;
            FreeCam::Drive(cam, knobs, input, 0.1f);
            ExpectTrue(cam.yaw.value > yaw.value);
            return {};
        }
        std::expected<void, ErrorCode> explicit_seed_opt_out_scene_reset_and_engine_recreation() {
            auto first = CameraEngine();
            if (!ExpectTrue(first.has_value()))
                return {};
            auto  engine   = std::move(*first);
            auto& entities = *engine->Entities();
            FreeCam::Step(*engine.Get(), 0.0f);
            const auto main = entities.SingletonEntity<Components::MainCameraTagComponent>();
            if (!ExpectTrue(main.HasValue()))
                return {};
            ExpectTrue(entities.Get<FreeCam::TagComponent>(main.value) != nullptr);
            FreeCam::Detach(entities);
            FreeCam::Step(*engine.Get(), 0.1f);
            ExpectTrue(entities.Get<FreeCam::TagComponent>(main.value) == nullptr);
            ExpectTrue(FreeCam::Attach(entities, 8.0f, false));
            ExpectEq(entities.Get<FreeCam::Component>(main.value)->speed, 8.0f);
            FreeCam::Detach(entities);
            engine->ClearScene();
            FreeCam::Step(*engine.Get(), 0.0f);
            const auto reset = entities.SingletonEntity<Components::MainCameraTagComponent>();
            ExpectTrue(reset.HasValue());
            if (reset.HasValue())
                ExpectTrue(entities.Get<FreeCam::TagComponent>(reset.value) != nullptr);
            engine      = {}; // renderer ownership permits one active engine at a time
            auto second = CameraEngine();
            if (!ExpectTrue(second.has_value()))
                return {};
            auto another = std::move(*second);
            FreeCam::Step(*another.Get(), 0.0f);
            const auto independent = another->Entities()->SingletonEntity<Components::MainCameraTagComponent>();
            ExpectTrue(independent.HasValue());
            if (independent.HasValue())
                ExpectTrue(another->Entities()->Get<FreeCam::Component>(independent.value) != nullptr);
            return {};
        }
        std::expected<void, ErrorCode> orbit_updates_each_camera_and_respects_freecam_ownership() {
            auto created = CameraEngine();
            if (!ExpectTrue(created.has_value()))
                return {};
            auto       engine   = std::move(*created);
            auto&      entities = *engine->Entities();
            const auto target   = entities.Spawn(Components::TransformComponent {.position = {4, 3, 2}});
            const auto rig      = CameraRig::TargetComponent {
                .target = target, .distance = 2, .targetDistance = 2, .yaw = 0, .pitch = 0, .targetOffset = FVec3::Zero(), .stiffness = 0
            };
            const auto a       = entities.Spawn(Components::CameraComponent {}, rig);
            auto       other   = rig;
            other.targetOffset = {0, 5, 0};
            const auto b       = entities.Spawn(Components::CameraComponent {}, other);
            CameraRig::Apply(entities, {}, 0.1f);
            ExpectTrue((entities.Get<Components::CameraComponent>(a)->camera.position - FVec3 {2, 3, 2}).LengthSquared() < 1e-6f);
            ExpectTrue((entities.Get<Components::CameraComponent>(b)->camera.position - FVec3 {2, 8, 2}).LengthSquared() < 1e-6f);
            entities.Attach(a, FreeCam::TagComponent {});
            entities.Get<Components::TransformComponent>(target)->position = {6, 3, 2};
            CameraRig::Apply(entities, {}, 0.1f);
            ExpectEq(entities.Get<Components::CameraComponent>(a)->camera.position.x, 2.0f);
            ExpectEq(entities.Get<Components::CameraComponent>(b)->camera.position.x, 4.0f);
            entities.Despawn(target);
            CameraRig::Apply(entities, {}, 0.1f);
            ExpectEq(entities.Get<Components::CameraComponent>(b)->camera.position.x, 4.0f);
            return {};
        }
        std::expected<void, ErrorCode> orbit_world_transform_zoom_clamps_smoothing_and_teleport() {
            auto created = CameraEngine();
            if (!ExpectTrue(created.has_value()))
                return {};
            auto                                engine   = std::move(*created);
            auto&                               entities = *engine->Entities();
            Components::WorldTransformComponent world;
            world.world[0, 3]                       = 4;
            world.world[1, 3]                       = 3;
            world.world[2, 3]                       = 2;
            const auto                       target = entities.Spawn(Components::TransformComponent {.position = {100, 100, 100}}, world);
            CameraRig::TargetComponent rig {
                .target = target, .distance = 2, .targetDistance = 2, .yaw = 0, .pitch = 0, .targetOffset = FVec3::Zero(), .stiffness = 1
            };
            const auto camera = entities.Spawn(Components::CameraComponent {}, rig);
            CameraRig::Apply(entities, {}, 0.1f);
            ExpectEq(entities.Get<CameraRig::TargetComponent>(camera)->smoothTargetPos.x, 4.0f);
            entities.Get<Components::WorldTransformComponent>(target)->world[0, 3] = 5;
            CameraRig::Apply(entities, {}, 0.1f);
            auto* updated = entities.Get<CameraRig::TargetComponent>(camera);
            ExpectTrue(updated->smoothTargetPos.x > 4 && updated->smoothTargetPos.x < 5);
            CameraRig::Apply(entities, {.look = {2, 10000}, .wheel = 10000, .lookButton = true}, 0.1f);
            ExpectEq(updated->targetDistance, 1.5f);
            ExpectEq(updated->pitch, -89.0f);
            CameraRig::Apply(entities, {.wheel = -10000}, 0.1f);
            ExpectEq(updated->targetDistance, 15.0f);
            entities.Get<Components::WorldTransformComponent>(target)->world[0, 3] = 100;
            CameraRig::Apply(entities, {}, 0.1f);
            ExpectEq(updated->smoothTargetPos.x, 100.0f);
            return {};
        }
        std::expected<void, ErrorCode> application_layers_drive_before_core_tick_without_modules() {
            struct Monitor {
                bool* ran;
                void  BeforeRender(COM::IEngine& engine, float) {
                    auto&      entities = *engine.Entities();
                    const auto camera   = entities.SingletonEntity<Components::MainCameraTagComponent>();
                    ExpectTrue(camera.HasValue());
                    if (camera.HasValue()) {
                        ExpectTrue(entities.Get<FreeCam::Component>(camera.value) != nullptr);
                        ExpectTrue(entities.Get<CameraRig::TargetComponent>(camera.value) != nullptr);
                    }
                    *ran = true;
                }
            };
            bool       ran    = false;
            const auto result = App(EngineConfig {.appName = "Camera layers", .width = 160, .height = 120, .validationMode = ValidationMode::Off, .headless = true})
                                    .AddLayer(FreeCam::Layer {})
                                    .AddLayer(CameraRig::Layer {})
                                    .AddLayer(Monitor {&ran})
                                    .Run([](COM::IEngine& engine, float) {
                                        if (engine.CurrentFrame() >= 2)
                                            engine.RequestClose();
                                    });
            ExpectTrue(result.has_value());
            ExpectTrue(ran);
            return {};
        }

        std::expected<void, ErrorCode> camera_look_at_and_declarative_camera_follow_component() {
            const auto cameraForward = [](const Camera& c) noexcept -> FVec3 {
                const RadF p = c.pitch.ToRadians();
                const RadF y = c.yaw.ToRadians();
                return FVec3 {Cos(y) * Cos(p), Sin(p), Sin(y) * Cos(p)}.Normalized();
            };

            Camera cam {};
            cam.position = {0.0f, 0.0f, 10.0f};
            cam.LookAt({0.0f, 0.0f, 0.0f});
            ExpectTrue(std::abs(cam.yaw.value - (-90.0f)) < 1e-3f);
            ExpectTrue(std::abs(cam.pitch.value) < 1e-3f);
            ExpectTrue((cameraForward(cam) - FVec3 {0.0f, 0.0f, -1.0f}).LengthSquared() < 1e-5f);

            // Degenerate zero-distance target leaves orientation unchanged; straight-up clamps pitch to 89 deg.
            cam.LookAt(cam.position);
            ExpectTrue(std::abs(cam.yaw.value - (-90.0f)) < 1e-3f);
            cam.LookAt({0.0f, 100.0f, 10.0f});
            ExpectTrue(std::abs(cam.pitch.value - 89.0f) < 1e-3f);

            auto created = CameraEngine();
            if (!ExpectTrue(created.has_value()))
                return {};
            auto       engine   = std::move(*created);
            auto&      entities = *engine->Entities();
            const auto mainCam  = entities.SingletonEntity<Components::MainCameraTagComponent>();
            if (!ExpectTrue(mainCam.HasValue()))
                return {};

            const Entity tracked = entities.Spawn(Components::TransformComponent {
                .position = {4.0f, 2.0f, -6.0f},
                .rotation = Quat::FromEulerDegrees({{0.0f, 90.0f, 0.0f}}),
            });
            entities.Attach(
                mainCam.value,
                Components::CameraFollowComponent {
                    .target           = tracked,
                    .offset           = {0.0f, 3.0f, 5.0f},
                    .lookAtOffset     = {0.0f, 1.0f, 0.0f},
                    .smoothing        = 0.0f,
                    .localSpaceOffset = false,
                }
            );

            ExpectTrue(engine->Tick(0.1f).HasValue());
            const auto* afterSnap = entities.Get<Components::CameraComponent>(mainCam.value);
            if (!ExpectTrue(afterSnap != nullptr))
                return {};
            ExpectTrue((afterSnap->camera.position - FVec3 {4.0f, 5.0f, -1.0f}).LengthSquared() < 1e-4f);
            const FVec3 expectedForward = (FVec3 {4.0f, 3.0f, -6.0f} - FVec3 {4.0f, 5.0f, -1.0f}).Normalized();
            ExpectTrue((cameraForward(afterSnap->camera) - expectedForward).LengthSquared() < 1e-4f);

            entities.Patch<Components::CameraFollowComponent>(mainCam.value, [](auto& follow) {
                follow.localSpaceOffset = true;
            });
            ExpectTrue(engine->Tick(0.1f).HasValue());
            const FVec3 localPose = entities.Get<Components::CameraComponent>(mainCam.value)->camera.position;
            // With +90 deg yaw and localSpaceOffset = true, offset (0, 3, 5) rotates away from world +Z.
            ExpectTrue(std::abs(localPose.z - (-1.0f)) > 1.0f);

            entities.Patch<Components::TransformComponent>(tracked, [](auto& tr) {
                tr.position = {20.0f, 2.0f, -6.0f};
            });
            entities.Patch<Components::CameraFollowComponent>(mainCam.value, [](auto& follow) {
                follow.localSpaceOffset = false;
                follow.smoothing        = 4.0f;
                follow.snapDistance     = 50.0f;
            });
            ExpectTrue(engine->Tick(0.1f).HasValue());
            const FVec3 smoothedPose = entities.Get<Components::CameraComponent>(mainCam.value)->camera.position;
            ExpectTrue(smoothedPose.x > localPose.x + 1.0f && smoothedPose.x < 19.0f);

            // Teleporting beyond snapDistance (50 m) snaps immediately on the next tick.
            entities.Patch<Components::TransformComponent>(tracked, [](auto& tr) {
                tr.position = {200.0f, 2.0f, -6.0f};
            });
            ExpectTrue(engine->Tick(0.1f).HasValue());
            ExpectTrue(std::abs(entities.Get<Components::CameraComponent>(mainCam.value)->camera.position.x - 200.0f) < 1e-3f);

            // Despawning the target leaves the camera pose untouched on subsequent ticks.
            entities.Despawn(tracked);
            ExpectTrue(engine->Tick(0.1f).HasValue());
            ExpectTrue(std::abs(entities.Get<Components::CameraComponent>(mainCam.value)->camera.position.x - 200.0f) < 1e-3f);
            return {};
        }
    };
};
} // namespace
