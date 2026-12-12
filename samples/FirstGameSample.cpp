// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include <Zahlen/App.hpp>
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
#include <Zahlen/Render/ResourceScope.hpp>
#include "PrimitiveEntity.hpp"
#include <Zahlen/Log.hpp>
#include <Zahlen/Math/Vec3.hpp>


struct Game {
    ZHLN::Entity       box {};
    ZHLN::Entity trigger {};
    ZHLN::ResourceScope fallbackResources {};

    void Start(ZHLN::IEngine& engine) {
        fallbackResources.Reset(*engine.Graphics());
        auto cacheRef = engine.Services()->Query<ZHLN::ISceneResourceCache>();
        auto* cache = cacheRef.Get();
        auto& entities = *engine.Entities();

        auto graphics = engine.Graphics()->Settings();
        graphics.environment.ambientExposure = 3.0f;
        graphics.environment.skyZenith = {0.08f, 0.18f, 0.34f, 1.0f};
        graphics.environment.skyHorizon = {0.40f, 0.55f, 0.72f, 1.0f};
        engine.Graphics()->ApplySettings(graphics);

        // Resource acquisition is explicit; fallback uploads belong to this
        // layer's ResourceScope, while cached resources are entity-bound.
        ZHLN::Entity floor = ZHLN::Samples::ComposePrimitive(
            engine, cache, fallbackResources, ZHLN::PrimitiveRecipe::Plane(30.0f), {},
            ZHLN::MaterialConfig::Basic(ZHLN::FVec4 {0.25f, 0.29f, 0.34f, 1.0f}));
        if (floor.IsValid()) {
            const auto body = engine.Simulation()->CreateStaticBody(ZHLN::Physics::Plane {}, ZHLN::Physics::Pose {});
            if (!body.HasValue() || entities.Attach(floor, ZHLN::Components::StaticBodyComponent {.bodyID = body.Value()}) == nullptr) {
                if (body.HasValue()) engine.Simulation()->DestroyBody(body.Value());
                entities.Despawn(floor);
                floor = {};
            }
        }

        box = ZHLN::Samples::ComposePrimitive(
            engine, cache, fallbackResources, ZHLN::PrimitiveRecipe::Box({0.55f, 0.55f, 0.55f}),
            ZHLN::Physics::Pose {.position = {0.0, 4.0, 0.0}},
            ZHLN::MaterialConfig::Basic(ZHLN::FVec4 {0.35f, 0.6f, 0.9f, 1.0f}));
        if (box.IsValid()) {
            const auto body = engine.Simulation()->CreateDynamicBody(
                ZHLN::Physics::Box {{0.55f, 0.55f, 0.55f}},
                ZHLN::Physics::Pose {.position = {0.0, 4.0, 0.0}}, ZHLN::Physics::DynamicMotion {});
            if (!body.HasValue() || entities.Attach(box, ZHLN::Components::DynamicBodyComponent {.bodyID = body.Value()}) == nullptr) {
                if (body.HasValue()) engine.Simulation()->DestroyBody(body.Value());
                entities.Despawn(box);
                box = {};
            }
        }

        const ZHLN::Physics::Pose triggerPose {.position = {0.0, 0.75, 0.0}};
        trigger = ZHLN::Samples::ComposePrimitive(
            engine, cache, fallbackResources, ZHLN::PrimitiveRecipe::Box({1.5f, 0.25f, 1.5f}), triggerPose,
            ZHLN::MaterialConfig::Basic(ZHLN::FVec4 {0.9f, 0.75f, 0.25f, 1.0f}));
        if (trigger.IsValid()) {
            const auto body = engine.Simulation()->CreateStaticBody(
                ZHLN::Physics::Box {{1.5f, 0.25f, 1.5f}}, triggerPose, ZHLN::Physics::Sensor {});
            if (!body.HasValue() || entities.Attach(trigger, ZHLN::Components::StaticBodyComponent {.bodyID = body.Value()}) == nullptr) {
                if (body.HasValue()) engine.Simulation()->DestroyBody(body.Value());
                entities.Despawn(trigger);
                trigger = {};
            }
        }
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

    void Tick(ZHLN::IEngine& engine, float dt) {
        (void)dt; // seconds since the previous frame; use for time-based logic
        for (const auto& ev : engine.Simulation()->TriggerEvents()) {
            if (ev.type == ZHLN::Physics::ContactType::Added &&
                ev.sensorEntity == trigger && ev.otherEntity == box) {
                ZHLN::LoggerView{engine.Logger()}.Info("Box entered trigger volume");
            }
        }
        if (engine.Actions()->KeyPressed(ZHLN::KeyCode::Escape, ZHLN::kPrimarySeat)) {
            engine.RequestClose();
        }
    }

    void Stop(ZHLN::IEngine&) {
        fallbackResources.Reset();
    }
};

int main(int argc, char* argv[]) {
    return ZHLN::App()
        .Title("My First Game")
        .Resolution(1280, 720)
        .AddLayer(Game{})
        .LoadPlugin("assets", nullptr, false)
        .Main(argc, argv);
}
