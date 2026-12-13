// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

// One concise engine-tier smoke suite for the COM seams that used to be
// spread across TestCOMApp / TestPlugin / TestSceneAssets /
// TestSceneResourceCache: plugin manifest parsing, the service registry,
// the event bus, AddSystem registration, and ResourceScope generation
// tracking. Deep policy matrices for each subsystem live (or deliberately
// do not live) elsewhere; this file only proves the seams still connect.

#include "TestsFramework.hpp"
#include "helpers/TestScene.hpp"

#include <App/PluginManifest.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/IEventBus.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/COM/ILogger.hpp>
#include <Zahlen/COM/IPlugin.hpp>
#include <Zahlen/COM/ISceneResourceCache.hpp>
#include <Zahlen/COM/IServiceRegistry.hpp>
#include <Zahlen/Core/SharedLibrary.hpp>
#include <Zahlen/COM/ScopedService.hpp>
#include <Zahlen/ECS/Systems.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/Render/ResourceScope.hpp>

#include <cstdint>

// Named (not anonymous) namespace: component/event types that cross
// Query<...> need a canonical type name, which unnamed entities cannot have.
namespace ZHLN::COMSmoke {

struct TickTag {
    uint32_t ticks = 0;
};

struct PingEvent {
    uint32_t value = 0;
};

void CountTicks(Query<TickTag&> tags, EventWriter<PingEvent> pings, FrameDt) {
    tags.Each([](TickTag& tag) { ++tag.ticks; });
    (void)pings.Publish(PingEvent {.value = 1});
}

} // namespace ZHLN::COMSmoke

namespace {

struct COMSmokeSuite {
    struct Tests {
        std::expected<void, ZHLN::Test::TestFailure> plugin_manifest_parses_and_rejects() {
            const auto parsed = ZHLN::Plugin::ParsePluginManifest(
                "[plugin]\nname = \"smoke\"\nlibrary = \"zahlen_plugin_smoke\"\napi = 1\n");
            if (!ZHLN::Test::ExpectTrue(parsed.has_value())) {
                return {};
            }
            ZHLN::Test::ExpectEq(parsed->name, std::string {"smoke"});
            ZHLN::Test::ExpectEq(parsed->library, std::string {"zahlen_plugin_smoke"});

            const auto rejected = ZHLN::Plugin::ParsePluginManifest("[plugin]\nname = \"smoke\"\n");
            ZHLN::Test::ExpectTrue(!rejected.has_value());
            return {};
        }

        std::expected<void, ZHLN::Test::TestFailure> service_registry_roundtrip() {
            auto created = ZHLN::Test::Scene::CreateHeadlessEngine("COM smoke: services");
            if (!ZHLN::Test::ExpectTrue(created.has_value())) {
                return {};
            }
            auto& engine = **created;
            auto* services = engine.Services();
            if (!ZHLN::Test::ExpectTrue(services != nullptr)) {
                return {};
            }
            ZHLN::ScopedService guard;
            const auto registered = guard.Register<ZHLN::ILogger>(*services, engine.Logger());
            if (!ZHLN::Test::ExpectTrue(registered.HasValue())) {
                return {};
            }
            auto queried = services->Query<ZHLN::ILogger>();
            ZHLN::Test::ExpectTrue(queried.Get() == engine.Logger());
            guard.Reset();
            ZHLN::Test::ExpectTrue(!services->Query<ZHLN::ILogger>());
            return {};
        }

        std::expected<void, ZHLN::Test::TestFailure> add_system_and_event_bus() {
            auto created = ZHLN::Test::Scene::CreateHeadlessEngine("COM smoke: systems");
            if (!ZHLN::Test::ExpectTrue(created.has_value())) {
                return {};
            }
            auto& engine = **created;
            auto& entities = *engine.Entities();
            const ZHLN::Entity entity = entities.Spawn(ZHLN::COMSmoke::TickTag {});
            if (!ZHLN::Test::ExpectTrue(entity.IsValid())) {
                return {};
            }

            auto system = ZHLN::AddSystem<&ZHLN::COMSmoke::CountTicks>(*engine.Scheduler(), ZHLN::System::Stage::Update);
            if (!ZHLN::Test::ExpectTrue(system.has_value())) {
                return {};
            }
            if (!ZHLN::Test::ExpectTrue(engine.Tick(1.0f / 60.0f).HasValue())) {
                return {};
            }
            const auto* tag = entities.Get<ZHLN::COMSmoke::TickTag>(entity);
            if (!ZHLN::Test::ExpectTrue(tag != nullptr)) {
                return {};
            }
            ZHLN::Test::ExpectEq(tag->ticks, 1u);

            engine.Events()->SwapBuffers();
            const auto pings = engine.Events()->Read<ZHLN::COMSmoke::PingEvent>();
            if (!ZHLN::Test::ExpectTrue(pings.HasValue())) {
                return {};
            }
            ZHLN::Test::ExpectEq(pings.Value().size, size_t {1});
            ZHLN::Test::ExpectEq(pings.Value()[0].value, 1u);
            system.value().Reset();
            return {};
        }

        std::expected<void, ZHLN::Test::TestFailure> resource_scope_tracks_device_generation() {
            auto created = ZHLN::Test::Scene::CreateHeadlessEngine("COM smoke: resources");
            if (!ZHLN::Test::ExpectTrue(created.has_value())) {
                return {};
            }
            auto& engine = **created;
            auto& graphics = *engine.Graphics();

            ZHLN::ResourceScope scope(graphics);
            ZHLN::Test::ExpectEq(scope.DeviceGeneration(), graphics.DeviceGeneration());
            ZHLN::Test::ExpectTrue(scope.MatchesDevice());

            const auto material = graphics.CreateMaterial(ZHLN::MaterialConfig::Basic());
            if (!ZHLN::Test::ExpectTrue(material.HasValue())) {
                return {};
            }
            scope.Track(material.Value());
            scope.Release();
            ZHLN::Test::ExpectTrue(scope.Empty());
            ZHLN::Test::ExpectTrue(!graphics.GetMaterial(material.Value()).HasValue());
            return {};
        }

        // End-to-end deferred spawn: an intent entity with birth velocity
        // resolves through the real assets plugin and is born moving.
        std::expected<void, ZHLN::Test::TestFailure> deferred_spawn_birth_velocity() {
            auto created = ZHLN::Test::Scene::CreateHeadlessEngine("COM smoke: deferred spawn");
            if (!ZHLN::Test::ExpectTrue(created.has_value())) {
                return {};
            }
            auto& engine = **created;

            ZHLN::SharedLibrary lib;
            if (!ZHLN::Test::ExpectTrue(lib.Open("lib/libzahlen_plugin_assets.so"))) {
                return {};
            }
            auto factory = ZHLN::COM::ResolveVerifiedSymbol<&ZHLN::COM::CreateAppLayerRaw>(lib);
            if (!ZHLN::Test::ExpectTrue(factory != nullptr)) {
                return {};
            }
            auto layer = factory(nullptr);
            if (!ZHLN::Test::ExpectTrue(layer.HasValue())) {
                return {};
            }
            ZHLN::COM::Ref<ZHLN::IAppLayer> plugin = ZHLN::COM::Ref<ZHLN::IAppLayer>::Adopt(layer.Value());
            if (!ZHLN::Test::ExpectTrue(plugin->OnStart(&engine).HasValue())) {
                return {};
            }

            auto& entities = *engine.Entities();
            const ZHLN::Entity entity = entities.Spawn(
                ZHLN::Components::TransformComponent {.position = {0.0f, 10.0f, 0.0f}},
                ZHLN::Components::WorldTransformComponent {},
                ZHLN::PrimitiveRecipeComponent {
                    .recipe   = ZHLN::PrimitiveRecipe::Box({0.5f, 0.5f, 0.5f}),
                    .material = ZHLN::MaterialConfig::Basic(),
                    .body     = ZHLN::SpawnBody::Dynamic,
                    .motion   = {.velocity = {12.0f, 0.0f, 0.0f}},
                });
            if (!ZHLN::Test::ExpectTrue(entity.IsValid())) {
                return {};
            }
            for (int i = 0; i < 30; ++i) {
                if (!ZHLN::Test::ExpectTrue(engine.Tick(1.0f / 60.0f).HasValue())) {
                    return {};
                }
            }
            const auto* dyn = entities.Get<ZHLN::Components::DynamicBodyComponent>(entity);
            const auto* transform = entities.Get<ZHLN::Components::TransformComponent>(entity);
            ZHLN::Test::ExpectTrue(dyn != nullptr);
            ZHLN::Test::ExpectTrue(transform != nullptr && transform->position.x > 4.0f);
            plugin->OnStop(&engine);
            return {};
        }
    };
};

} // namespace
