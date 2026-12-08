// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#include <Camera/TargetCamera.hpp>
#include <TestsFramework.hpp>
#include "helpers/TestScene.hpp"
#include <Zahlen/App.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/IFramePipeline.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/COM/ISimulation.hpp>
#include <Zahlen/COM/IState.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <cmath>
#include <limits>

namespace {
using namespace ZHLN;
using Test::ExpectEq;
using Test::ExpectTrue;
auto StagedEngine() {
    return Test::Scene::CreateHeadlessEngine("Staged frames", 160, 120);
}
struct FramePipelineSuite {
    struct Tests {
        std::expected<void, ZHLN::Test::TestFailure> application_preserves_typed_start_failure_and_stops_only_entered_layers_in_reverse() {
            std::vector<int> order;
            struct First {
                std::vector<int>* order;
                void              Start(IEngine&) {
                    order->push_back(1);
                }
                void Stop(IEngine& e) {
                    ExpectEq(e.CurrentFrame(), uint64_t(0));
                    order->push_back(5);
                }
            };
            struct Fails {
                std::vector<int>* order;
                auto              Start(IEngine&) -> std::expected<void, AppFailure> {
                    order->push_back(2);
                    return std::unexpected(AppFailure(AppError::SubsystemFailure));
                }
                void Tick(IEngine&, float) {
                    order->push_back(99);
                }
                void Stop(IEngine& e) {
                    ExpectEq(e.CurrentFrame(), uint64_t(0));
                    order->push_back(4);
                }
            };
            struct Unvisited {
                std::vector<int>* order;
                void              Start(IEngine&) {
                    order->push_back(98);
                }
                void Stop(IEngine&) {
                    order->push_back(97);
                }
            };
            auto result = App(EngineConfig {.width = 160, .height = 120, .validationMode = ValidationMode::Off, .headless = true})
                              .AddLayer(First {&order})
                              .AddLayer(Fails {&order})
                              .AddLayer(Unvisited {&order})
                              .Run();
            ExpectTrue(!result.has_value());
            if (!result)
                ExpectTrue(result.error() == AppError::SubsystemFailure);
            ExpectTrue(order == std::vector<int>({1, 2, 4, 5}));
            return {};
        }
        std::expected<void, ZHLN::Test::TestFailure> application_tick_failure_stops_before_ui_simulation_and_later_ticks() {
            int later = 0, stopped = 0;
            struct Fails {
                int* stopped;
                auto Tick(IEngine&, float) -> std::expected<void, AppFailure> {
                    return std::unexpected(AppFailure(AppError::SubsystemFailure));
                }
                void UI(IEngine&) {
                    ExpectTrue(false);
                }
                void Stop(IEngine& e) {
                    ExpectEq(e.CurrentFrame(), uint64_t(0));
                    ++*stopped;
                }
            };
            struct Later {
                int* later;
                void Tick(IEngine&, float) {
                    ++*later;
                }
            };
            auto result = App(EngineConfig {.width = 160, .height = 120, .validationMode = ValidationMode::Off, .headless = true})
                              .AddLayer(Fails {&stopped})
                              .AddLayer(Later {&later})
                              .Run();
            ExpectTrue(!result.has_value());
            if (!result)
                ExpectTrue(result.error() == AppError::SubsystemFailure);
            ExpectEq(later, 0);
            ExpectEq(stopped, 1);
            return {};
        }
        std::expected<void, ZHLN::Test::TestFailure> copied_graphics_info_can_share_a_settings_query_and_survives_recreation() {
            auto created = StagedEngine();
            if (!ExpectTrue(created.has_value()))
                return {};
            auto       engine   = std::move(*created);
            const auto info     = engine->Graphics()->GetDeviceInfo();
            const auto settings = engine->Graphics()->Settings();
            (void)settings;
            const std::string copiedName(std::string_view(info.gpuName));
            ExpectTrue(!copiedName.empty());
            ExpectTrue(!std::string_view(info.rendererName).empty());
            const auto generation = engine->DeviceGeneration();
            ExpectTrue(engine->RecreateGraphicsDevice().HasValue());
            ExpectTrue(engine->DeviceGeneration() > generation);
            ExpectEq(std::string(std::string_view(info.gpuName)), copiedName);
            const auto current = engine->Graphics()->GetDeviceInfo();
            ExpectEq(std::string(std::string_view(current.gpuName)), copiedName);
            return {};
        }
        std::expected<void, ZHLN::Test::TestFailure> query_and_strict_frame_protocol_preserve_clock_and_projection() {
            auto created = StagedEngine();
            if (!ExpectTrue(created.has_value()))
                return {};
            auto engine   = std::move(*created);
            auto pipeline = engine.cast<IFramePipeline>();
            if (!ExpectTrue(bool(pipeline)))
                return {};
            auto root = pipeline.cast<IEngine>();
            ExpectEq(root.Get(), engine.Get());
            ExpectTrue(!pipeline->FramePending());
            const auto initialViewport = engine->Graphics()->Viewport();
            ExpectEq(initialViewport.width, uint32_t {160});
            ExpectEq(initialViewport.height, uint32_t {120});
            const auto noFrame = pipeline->FinishFrame();
            ExpectTrue(!noFrame.HasValue() && noFrame.Error() == FramePipelineError::NoPendingFrame);
            pipeline->CancelFrame();
            for (const float dt: {-1.0f, std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()}) {
                const auto bad = pipeline->AdvanceFrame(dt);
                ExpectTrue(!bad.HasValue() && bad.Error() == FramePipelineError::InvalidDeltaTime);
            }
            ExpectEq(engine->CurrentFrame(), uint64_t {0});
            ExpectTrue(pipeline->AdvanceFrame(0).HasValue());
            ExpectTrue(pipeline->FramePending());
            const auto camera = engine->Entities()->Unique<Components::CameraComponent>();
            ExpectTrue(camera != nullptr);
            if (camera)
                ExpectEq(camera->frameCounter, uint32_t {0});
            const auto duplicate = pipeline->AdvanceFrame(10.0f);
            ExpectTrue(!duplicate.HasValue() && duplicate.Error() == FramePipelineError::FrameInProgress);
            ExpectTrue(!engine->Tick(10.0f).HasValue());
            ExpectTrue(!engine->RecreateGraphicsDevice().HasValue());
            ExpectEq(engine->CurrentFrame(), uint64_t {0});
            ExpectTrue(pipeline->FinishFrame().HasValue());
            ExpectEq(engine->CurrentFrame(), uint64_t {1});
            if (camera)
                ExpectEq(camera->frameCounter, uint32_t {1});
            ExpectTrue(!pipeline->FinishFrame().HasValue());
            ExpectTrue(pipeline->AdvanceFrame(0).HasValue());
            pipeline->CancelFrame();
            ExpectEq(engine->CurrentFrame(), uint64_t {2});
            if (camera)
                ExpectEq(camera->frameCounter, uint32_t {1});
            ExpectTrue(engine->Tick(0).HasValue());
            ExpectEq(engine->CurrentFrame(), uint64_t {3});
            if (camera)
                ExpectEq(camera->frameCounter, uint32_t {2});
            return {};
        }
        std::expected<void, ZHLN::Test::TestFailure> orbit_reads_same_frame_physics_world_pose_before_projection() {
            auto created = StagedEngine();
            if (!ExpectTrue(created.has_value()))
                return {};
            auto       engine   = std::move(*created);
            auto       pipeline = engine.cast<IFramePipeline>();
            auto&      entities = *engine->Entities();
            const auto body     = Test::Scene::AddDynamicBoxBody(*engine->Simulation(), {0.5f, 0.5f, 0.5f}, {0, 10, 0});
            if (!ExpectTrue(body != Physics::DynamicBodyID {}))
                return {};
            const auto target = entities.Spawn(
                Components::TransformComponent {.position = {0, 10, 0}}, Components::WorldTransformComponent {},
                Components::DynamicBodyComponent {.bodyID = body}
            );
            const auto cameraID = entities.UniqueEntity<Components::MainCameraTagComponent>();
            if (!ExpectTrue(cameraID.HasValue()))
                return {};
            entities.Attach(
                cameraID.Value(), CameraRig::TargetComponent {
                                    .target = target, .distance = 2, .targetDistance = 2, .yaw = 0, .pitch = 0, .targetOffset = FVec3::Zero(), .stiffness = 0
                                }
            );
            // Warm committed CPU snapshots without submitting any frame.
            for (int i = 0; i < 2; ++i) {
                ExpectTrue(pipeline->AdvanceFrame(1.0f / 60.0f).HasValue());
                pipeline->CancelFrame();
            }
            const auto before = entities.Get<Components::WorldTransformComponent>(target)->world;
            ExpectTrue(pipeline->AdvanceFrame(0.025f).HasValue());
            const auto world = entities.Get<Components::WorldTransformComponent>(target)->world;
            ExpectTrue(world[1, 3] < before[1, 3]);
            const auto physicsBeforeFinish = engine->Simulation()->BodyPosition(body);
            ExpectTrue(physicsBeforeFinish.HasValue());
            auto* camera = entities.Get<Components::CameraComponent>(cameraID.Value());
            ExpectEq(camera->frameCounter, uint32_t {0});
            CameraRig::Apply(entities, {}, 0.025f);
            ExpectTrue(std::abs(camera->camera.position.x - (world[0, 3] - 2.0f)) < 1e-5f);
            ExpectTrue(std::abs(camera->camera.position.y - world[1, 3]) < 1e-5f);
            const auto expectedVP = camera->camera.GetProjectionMatrix(160.0f / 120.0f) * camera->camera.GetViewMatrix();
            ExpectTrue(pipeline->FinishFrame().HasValue());
            ExpectEq(camera->frameCounter, uint32_t {1});
            ExpectTrue(camera->unjitteredViewProj == expectedVP);
            const auto physicsAfterFinish = engine->Simulation()->BodyPosition(body);
            ExpectTrue(physicsAfterFinish.HasValue());
            if (physicsBeforeFinish.HasValue() && physicsAfterFinish.HasValue())
                ExpectEq(physicsBeforeFinish.Value().y, physicsAfterFinish.Value().y); // no double simulation
            const auto* committed = entities.Get<Components::WorldTransformComponent>(target);
            ExpectTrue(committed->world == committed->previous);
            return {};
        }
        std::expected<void, ZHLN::Test::TestFailure> local_target_edits_are_propagated_before_host_camera_and_cancel_preserves_history() {
            auto created = StagedEngine();
            if (!ExpectTrue(created.has_value()))
                return {};
            auto       engine   = std::move(*created);
            auto       pipeline = engine.cast<IFramePipeline>();
            auto&      entities = *engine->Entities();
            const auto target   = entities.Spawn(Components::TransformComponent {.position = {4, 3, 2}}, Components::WorldTransformComponent {});
            const auto camera   = entities.Spawn(
                Components::CameraComponent {},
                CameraRig::TargetComponent {
                    .target = target, .distance = 2, .targetDistance = 2, .yaw = 0, .pitch = 0, .targetOffset = FVec3::Zero(), .stiffness = 0
                }
            );
            ExpectTrue(pipeline->AdvanceFrame(0).HasValue());
            CameraRig::Apply(entities, {}, 0);
            ExpectEq(entities.Get<Components::CameraComponent>(camera)->camera.position.x, 2.0f);
            pipeline->CancelFrame();
            const auto* world = entities.Get<Components::WorldTransformComponent>(target);
            ExpectTrue(world->previous == Mat4x4::Identity());
            ExpectTrue(world->world != world->previous);
            entities.Get<Components::TransformComponent>(target)->position.x = 9;
            ExpectTrue(pipeline->AdvanceFrame(0).HasValue());
            CameraRig::Apply(entities, {}, 0);
            ExpectEq(entities.Get<Components::CameraComponent>(camera)->camera.position.x, 7.0f);
            ExpectTrue(pipeline->FinishFrame().HasValue());
            return {};
        }
        std::expected<void, ZHLN::Test::TestFailure> scene_replacement_cancels_pending_render_and_allows_the_next_frame() {
            auto created = StagedEngine();
            if (!ExpectTrue(created.has_value()))
                return {};
            auto       engine   = std::move(*created);
            auto       pipeline = engine.cast<IFramePipeline>();
            const auto entity   = engine->Entities()->Spawn(Components::TransformComponent {});
            ExpectTrue(pipeline->AdvanceFrame(0).HasValue());
            engine->ClearScene();
            ExpectTrue(!pipeline->FramePending());
            ExpectTrue(!engine->Entities()->IsAlive(entity));
            ExpectEq(engine->CurrentFrame(), uint64_t {1});
            ExpectTrue(!pipeline->FinishFrame().HasValue());
            ExpectTrue(engine->Tick(0).HasValue());
            ExpectEq(engine->CurrentFrame(), uint64_t {2});
            return {};
        }
        std::expected<void, ZHLN::Test::TestFailure> application_camera_layer_follows_current_host_edits_not_previous_frame() {
            struct Monitor {
                Entity* target;
                int*    observations;
                void    BeforeRender(IEngine& engine, float) {
                    const auto* world  = engine.Entities()->Get<Components::WorldTransformComponent>(*target);
                    const auto* camera = engine.Entities()->Unique<Components::CameraComponent>();
                    ExpectTrue(world && camera);
                    if (world && camera) {
                        ExpectTrue(std::abs(camera->camera.position.x - (world->world[0, 3] - 2)) < 1e-5f);
                        ExpectEq(world->world[0, 3], engine.CurrentFrame() == 0 ? 5.0f : 8.0f);
                    }
                    ++*observations;
                }
            };
            Entity     target {};
            int        observations = 0;
            const auto result =
                App(EngineConfig {.appName = "Current frame orbit", .width = 160, .height = 120, .validationMode = ValidationMode::Off, .headless = true})
                    .OnStart([&](IEngine& engine) {
                        auto& entities  = *engine.Entities();
                        target          = entities.Spawn(Components::TransformComponent {}, Components::WorldTransformComponent {});
                        const auto main = entities.UniqueEntity<Components::MainCameraTagComponent>();
                        if (main.HasValue())
                            entities.Attach(
                                main.Value(),
                                CameraRig::TargetComponent {
                                    .target = target, .distance = 2, .targetDistance = 2, .yaw = 0, .pitch = 0, .targetOffset = FVec3::Zero(), .stiffness = 0
                                }
                            );
                    })
                    .AddLayer(CameraRig::Layer {})
                    .AddLayer(Monitor {&target, &observations})
                    .Run([&](IEngine& engine, float) {
                        if (engine.CurrentFrame() >= 2) {
                            engine.RequestClose();
                            return;
                        }
                        engine.Entities()->Get<Components::TransformComponent>(target)->position.x = engine.CurrentFrame() == 0 ? 5 : 8;
                    });
            ExpectTrue(result.has_value());
            ExpectEq(observations, 2);
            return {};
        }
        std::expected<void, ZHLN::Test::TestFailure> application_before_render_failure_cancels_before_stop() {
            struct Layer {
                bool* stopped;
                auto  BeforeRender(IEngine& engine, float) -> std::expected<void, AppFailure> {
                    auto pipeline = COM::Ref<IFramePipeline>::Adopt(engine.Query<IFramePipeline>());
                    ExpectTrue(pipeline->FramePending());
                    ExpectEq(engine.CurrentFrame(), uint64_t {0});
                    return std::unexpected(AppFailure(AppError::SubsystemFailure));
                }
                void Stop(IEngine& engine) {
                    auto pipeline = COM::Ref<IFramePipeline>::Adopt(engine.Query<IFramePipeline>());
                    ExpectTrue(!pipeline->FramePending());
                    ExpectEq(engine.CurrentFrame(), uint64_t {1});
                    const auto camera = engine.Entities()->Unique<Components::CameraComponent>();
                    ExpectTrue(camera && camera->frameCounter == 0);
                    *stopped = true;
                }
            };
            bool       stopped = false;
            const auto result  = App(EngineConfig {.appName = "Before render failure", .width = 160, .height = 120, .validationMode = ValidationMode::Off, .headless = true})
                                     .AddLayer(Layer {&stopped})
                                     .Run();
            ExpectTrue(!result.has_value());
            if (!result)
                ExpectTrue(result.error() == AppError::SubsystemFailure);
            ExpectTrue(stopped);
            return {};
        }
        std::expected<void, ZHLN::Test::TestFailure> primary_camera_resolution_and_unique_queries() {
            auto created = StagedEngine();
            if (!ExpectTrue(created.has_value()))
                return {};
            auto  engine   = std::move(*created);
            auto& entities = *engine->Entities();

            const auto initialMain = entities.UniqueEntity<Components::MainCameraTagComponent>();
            if (!ExpectTrue(initialMain.HasValue()))
                return {};
            const Entity firstCam = initialMain.Value();
            ExpectTrue(entities.Unique<Components::CameraComponent>() != nullptr);

            // 1. Sole untagged camera: previously triggered an unchecked OOB on
            // MainCameraTagComponent entities[0] inside RenderSystem::RenderMain.
            ExpectTrue(entities.Detach<Components::MainCameraTagComponent>(firstCam));
            ExpectTrue(!entities.UniqueEntity<Components::MainCameraTagComponent>().HasValue());
            ExpectTrue(entities.Unique<Components::CameraComponent>() != nullptr);
            ExpectTrue(engine->Tick(0.0f).HasValue());
            ExpectEq(engine->CurrentFrame(), uint64_t {1});

            // 1b. Orphan MainCameraTagComponent without CameraComponent still falls back safely.
            const Entity orphanTag = entities.Spawn(Components::MainCameraTagComponent {});
            ExpectTrue(engine->Tick(0.0f).HasValue());
            ExpectEq(engine->CurrentFrame(), uint64_t {2});
            ExpectTrue(entities.Detach<Components::MainCameraTagComponent>(orphanTag));

            // 2. Two cameras where the second entity carries MainCameraTagComponent:
            // Unique* refuses ambiguous CameraComponent pools, while LODSystem and
            // CullingSystem resolve the tagged camera instead of entities[0].
            ExpectTrue(entities.Patch<Components::CameraComponent>(firstCam, [](Components::CameraComponent& cc) {
                cc.camera.position = FVec3 {1000.0f, 0.0f, 0.0f};
                cc.frozenViewProj  = Mat4x4::Identity();
            }));
            Components::CameraComponent secondCamDesc {};
            secondCamDesc.camera.position = FVec3::Zero();
            secondCamDesc.frozenViewProj  = Mat4x4::Identity();
            const Entity secondCam        = entities.Spawn(Components::MainCameraTagComponent {}, secondCamDesc);

            ExpectTrue(!entities.UniqueEntity<Components::CameraComponent>().HasValue());
            ExpectTrue(entities.Unique<Components::CameraComponent>() == nullptr);
            bool patchedAmbiguous = false;
            ExpectTrue(!entities.PatchUnique<Components::CameraComponent>([&](auto&) { patchedAmbiguous = true; }));
            ExpectTrue(!patchedAmbiguous);
            const auto uniqueMain = entities.UniqueEntity<Components::MainCameraTagComponent>();
            ExpectTrue(uniqueMain.HasValue() && uniqueMain.Value() == secondCam);

            Components::LODComponent lodDesc {};
            lodDesc.count              = 2;
            lodDesc.currentLOD         = 1;
            lodDesc.levels[0].distance = 10.0f;
            lodDesc.levels[1].distance = 2000.0f;
            const Entity lodEntity     = entities.Spawn(
                Components::TransformComponent {.position = FVec3 {0.0f, 0.0f, -5.0f}},
                Components::MeshComponent {.flags = DrawFlags::Hidden},
                lodDesc
            );

            engine->State()->SetFreezeFrustum(true);
            ExpectTrue(engine->Tick(0.0f).HasValue());
            ExpectEq(engine->CurrentFrame(), uint64_t {3});

            const auto* lodAfter = entities.Get<Components::LODComponent>(lodEntity);
            ExpectTrue(lodAfter != nullptr);
            if (lodAfter != nullptr)
                ExpectEq(lodAfter->currentLOD, uint8_t {0});

            const auto* firstAfter  = entities.Get<Components::CameraComponent>(firstCam);
            const auto* secondAfter = entities.Get<Components::CameraComponent>(secondCam);
            ExpectTrue(firstAfter != nullptr && secondAfter != nullptr);
            if (firstAfter != nullptr && secondAfter != nullptr) {
                ExpectTrue(secondAfter->frozenViewProj != Mat4x4::Identity());
                ExpectTrue(secondAfter->frozenViewProj == secondAfter->unjitteredViewProj);
                ExpectTrue(firstAfter->frozenViewProj == Mat4x4::Identity());
            }

            // 3. Zero cameras: Unique* is disengaged and ticking completes cleanly.
            ExpectTrue(entities.Detach<Components::CameraComponent>(firstCam));
            ExpectTrue(entities.Detach<Components::CameraComponent>(secondCam));
            ExpectTrue(!entities.UniqueEntity<Components::CameraComponent>().HasValue());
            ExpectTrue(entities.Unique<Components::CameraComponent>() == nullptr);
            ExpectTrue(engine->Tick(0.0f).HasValue());
            ExpectEq(engine->CurrentFrame(), uint64_t {4});
            return {};
        }
    };
};
} // namespace
