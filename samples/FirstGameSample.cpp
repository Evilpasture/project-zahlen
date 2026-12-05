// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include <Zahlen/App.hpp>
#include <Zahlen/COM/IActionContext.hpp>
#include <Zahlen/COM/IAssetLibrary.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/COM/ILogger.hpp>
#include <Zahlen/COM/ISimulation.hpp>
#include <Zahlen/COM/LoggerView.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/Engine/SceneSpawn.hpp>
#include <Zahlen/Render/GeometryPrimitives.hpp>
#include <Zahlen/Log.hpp>
#include <Zahlen/Math/Vec3.hpp>


struct Game {
    ZHLN::Entity box {};
    ZHLN::Entity trigger {};

    void Start(ZHLN::COM::IEngine& engine) {
        auto& entities = *engine.Entities();

        auto graphics = engine.Graphics()->Settings();
        graphics.environment.ambientExposure = 3.0f;
        graphics.environment.skyZenith = {0.08f, 0.18f, 0.34f, 1.0f};
        graphics.environment.skyHorizon = {0.40f, 0.55f, 0.72f, 1.0f};
        engine.Graphics()->ApplySettings(graphics);

        // Three primitives, generated here: the floor, one falling box, and a
        // sensor volume. SceneSpawn uploads the streams, registers the handles
        // and composes each entity with its body role.
        const auto         ctx       = ZHLN::SceneSpawn::CtxOf(engine);
        const auto         floorMesh = ZHLN::GeometryPrimitives::MakePlane(30.0f);
        const ZHLN::Entity floor     = ZHLN::SceneSpawn::Static(
            ctx, floorMesh, ZHLN::Physics::Plane {},
            ZHLN::SceneSpawn::MeshOptions {},
            ZHLN::COM::MaterialConfig::Basic(ZHLN::FVec4{0.25f, 0.29f, 0.34f, 1.0f})
        );

        const auto boxMesh = ZHLN::GeometryPrimitives::MakeBox(ZHLN::FVec3{0.55f, 0.55f, 0.55f});
        box                = ZHLN::SceneSpawn::Dynamic(
            ctx, boxMesh,
            ZHLN::Physics::Box {ZHLN::FVec3{0.55f, 0.55f, 0.55f}},
            ZHLN::SceneSpawn::MeshOptions {.pose = {.position = {0.0, 4.0, 0.0}}},
            ZHLN::COM::MaterialConfig::Basic(ZHLN::FVec4{0.35f, 0.6f, 0.9f, 1.0f})
        );

        const auto triggerMesh = ZHLN::GeometryPrimitives::MakeBox(ZHLN::FVec3{1.5f, 0.25f, 1.5f});
        trigger                = ZHLN::SceneSpawn::Static(
            ctx, triggerMesh,
            ZHLN::Physics::Box {ZHLN::FVec3{1.5f, 0.25f, 1.5f}},
            ZHLN::SceneSpawn::MeshOptions {.pose = {.position = {0.0, 0.75, 0.0}}},
            ZHLN::SceneSpawn::EnsureMaterial(ctx, ZHLN::COM::MaterialConfig::Basic(ZHLN::FVec4{0.9f, 0.75f, 0.25f, 1.0f})),
            ZHLN::Physics::Sensor {}
        );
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
            ZHLN::COM::LoggerView{engine.Logger()}.Error("Could not create the example scene");
            engine.RequestClose();
            return;
        }

        const auto cameras = entities.EntitiesWith<ZHLN::Components::CameraComponent>();
        if (!cameras.empty()) {
            entities.Patch<ZHLN::Components::CameraComponent>(cameras.front(), [](auto& camera) {
                camera.camera.position = {0.0f, 4.0f, 11.0f};
                camera.camera.LookAt({0.0f, 1.5f, 0.0f});
            });
            entities.Attach(
                cameras.front(),
                ZHLN::Components::CameraFollowComponent{
                    .target = box,
                    .offset = {0.0f, 3.0f, 11.0f},
                    .lookAtOffset = {0.0f, 0.5f, 0.0f},
                    .smoothing = 6.0f});
        }
    }

    void Tick(ZHLN::COM::IEngine& engine, float dt) {
        (void)dt; // seconds since the previous frame; use for time-based logic
        for (const auto& ev : engine.Simulation()->TriggerEvents()) {
            if (ev.type == ZHLN::Physics::ContactType::Added &&
                ev.sensorEntity == trigger && ev.otherEntity == box) {
                ZHLN::COM::LoggerView{engine.Logger()}.Info("Box entered trigger volume");
            }
        }
        if (engine.Actions()->KeyPressed(ZHLN::KeyCode::Escape, ZHLN::kPrimarySeat)) {
            engine.RequestClose();
        }
    }
};

int main(int argc, char* argv[]) {
    return ZHLN::App()
        .Title("My First Game")
        .Resolution(1280, 720)
        .AddLayer(Game{})
        .Main(argc, argv);
}
