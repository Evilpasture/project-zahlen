// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include <App/App.hpp>
#include <Zahlen/COM/IActionContext.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/COM/ILogger.hpp>
#include <Zahlen/COM/ISceneResourceCache.hpp>
#include <Zahlen/COM/ISimulation.hpp>
#include <Zahlen/COM/IServiceRegistry.hpp>
#include <Zahlen/COM/LoggerView.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/Physics/PhysicsShapes.hpp>
#include <Zahlen/Physics/PhysicsValues.hpp>
#include <App/Spawn.hpp>
#include <Camera/TargetCamera.hpp>
#include <Zahlen/ECS/PrimaryCamera.hpp>
#include <Zahlen/Log.hpp>
#include <Zahlen/Math/Vec3.hpp>


struct Game {
    ZHLN::Entity       box {};
    ZHLN::Entity trigger {};

    void Start(ZHLN::IEngine& engine) {
        auto& entities = *engine.Entities();

        auto graphics = engine.Graphics()->Settings();
        graphics.environment.ambientExposure = 3.0f;
        graphics.environment.skyZenith = {0.08f, 0.18f, 0.34f, 1.0f};
        graphics.environment.skyHorizon = {0.40f, 0.55f, 0.72f, 1.0f};
        engine.Graphics()->ApplySettings(graphics);

        // Deferred spawning: the entities (and the camera-follow target)
        // exist immediately; mesh and physics bodies arrive when the
        // assets plugin's resolution system runs.
        ZHLN::Entity floor = ZHLN::SpawnPlane(engine, 30.0f, {},
            ZHLN::MaterialConfig::Basic(ZHLN::FVec4 {0.25f, 0.29f, 0.34f, 1.0f}));
        box = ZHLN::SpawnBox(engine, {0.55f, 0.55f, 0.55f},
            ZHLN::Physics::Pose {.position = {0.0, 4.0, 0.0}},
            ZHLN::MaterialConfig::Basic(ZHLN::FVec4 {0.35f, 0.6f, 0.9f, 1.0f}), ZHLN::SpawnBody::Dynamic);
        trigger = ZHLN::SpawnBox(engine, {1.5f, 0.25f, 1.5f},
            ZHLN::Physics::Pose {.position = {0.0, 0.75, 0.0}},
            ZHLN::MaterialConfig::Basic(ZHLN::FVec4 {0.9f, 0.75f, 0.25f, 1.0f}), ZHLN::SpawnBody::Sensor);
        const auto sun = entities.Spawn(
            ZHLN::Components::SunTagComponent{},
            ZHLN::Components::LightComponent{
                .type = ZHLN::LightType::Sun,
                .color = ZHLN::FVec3{1.0f, 0.95f, 0.85f},
                .intensity = 32.0f,
                .direction = ZHLN::FVec3{0.45f, 1.0f, 0.30f}.Normalized(),
                .castsShadow = true});
        if (floor == ZHLN::Entity {} || box == ZHLN::Entity {} ||
            trigger == ZHLN::Entity {} || sun == ZHLN::Entity {}) {
            ZHLN::LoggerView{engine.Logger()}.Error("Could not create the example scene");
            engine.RequestClose();
            return;
        }

        if (auto* camera = ZHLN::PrimaryCamera(entities)) {
            camera->position = {0.0f, 4.0f, 11.0f};
            camera->LookAt({0.0f, 1.5f, 0.0f});
            entities.Attach(
                ZHLN::PrimaryCameraEntity(entities),
                ZHLN::CameraRig::TargetComponent{
                    .target         = box,
                    .distance       = 11.4f,
                    .targetDistance = 11.4f,
                    .pitch          = ZHLN::DegF {-15.0f},
                    .targetOffset   = {0.0f, 0.5f, 0.0f},
                    .stiffness      = 6.0f});
        }
    }

    void Tick(ZHLN::IEngine& engine, float dt) {
        (void)dt; // seconds since the previous frame; use for time-based logic
        for (const auto& ev : engine.Simulation()->TriggerEvents()) {
            if (ev.type == ZHLN::Physics::ContactType::Added &&
                ev.sensorEntity == trigger && ev.otherEntity == box) {
                ZHLN::LoggerView{engine.Logger()}.Info("Box entered trigger volume");
            }
        }
        if (engine.Actions()->KeyPressed(ZHLN::KeyCode::Escape)) {
            engine.RequestClose();
        }
    }

    void Stop(ZHLN::IEngine&) {
    }
};

int main(int argc, char* argv[]) {
    return ZHLN::App()
        .Title("My First Game")
        .Resolution(1280, 720)
        .AddLayer(Game{})
        .AddLayer(ZHLN::CameraRig::Layer{})
        .LoadPlugin("assets", nullptr, false)
        .Main(argc, argv);
}
