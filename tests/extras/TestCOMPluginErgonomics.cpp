// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

// Ergonomics smoke tests for the user-facing system surface: a free function
// whose parameters are a typed Query<...> and FrameDt, driven over a
// renderer-free LogicWorld. The raw transport underneath (System::Spec,
// RunContext*, ICommandBuffer, IEventBus guards) is internal ABI and is not
// re-tested here; scheduler registration itself is covered by the engine-tier
// frame pipeline suites.

#include "TestsFramework.hpp"
#include "helpers/TestScene.hpp"

#include <Zahlen/COM/ILogicWorld.hpp>
#include <Zahlen/ECS/Query.hpp>
#include <Zahlen/ECS/Systems.hpp>

#include <algorithm>
#include <cstdint>

namespace ZHLN::TestPluginErgonomics {

struct Velocity {
    float vx = 0.0f;
    float vy = 0.0f;
    float vz = 0.0f;
};

struct Position {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

struct Health {
    int32_t current = 100;
    int32_t max     = 100;
};

struct TagA {
    uint32_t id = 0;
};

struct TagB {
    uint32_t id = 0;
};

struct DamageEvent {
    Entity  target {};
    int32_t amount = 0;
};

// Events that cross IEventBus must stay fixed-layout value types.
static_assert(ZHLN::Event<DamageEvent>);

// The ergonomic shape under test: component access is declared in the
// signature (const Velocity& read, Position& write) and dt arrives as the
// ambient FrameDt value, not a raw float the caller could mix up.
void IntegrateVelocity(Query<const Velocity&, Position&> bodies, FrameDt dt) {
    bodies.Each([dt](const Velocity& velocity, Position& position) {
        position.x += velocity.vx * dt.value;
        position.y += velocity.vy * dt.value;
        position.z += velocity.vz * dt.value;
    });
}

void HealTagged(Query<Health&, const TagA&, Without<TagB>> tagged, FrameDt) {
    tagged.Each([](Health& health, const TagA&) {
        health.current = std::min(health.max, health.current + 5);
    });
}

} // namespace ZHLN::TestPluginErgonomics

namespace {

using namespace ZHLN::TestPluginErgonomics;

struct COMPluginErgonomicsTestSuite {
    struct Tests {
        std::expected<void, ZHLN::Test::TestFailure> query_system_integrates_velocity() {
            auto world = ZHLN::Test::Scene::CreateLogicWorld();
            if (!ZHLN::Test::ExpectTrue(world.has_value())) {
                return {};
            }
            auto& entities = *(*world)->Entities();

            const ZHLN::Entity moving = entities.Spawn(Position {}, Velocity {.vx = 2.0f, .vz = -1.0f});
            const ZHLN::Entity still  = entities.Spawn(Position {.x = 5.0f});
            const ZHLN::Entity rising = entities.Spawn(Position {.x = 1.0f, .y = 1.0f, .z = 1.0f}, Velocity {.vy = 3.0f});

            auto query = ZHLN::Query<const Velocity&, Position&>::From(entities);
            if (!ZHLN::Test::ExpectTrue(query.HasValue())) {
                return {};
            }
            IntegrateVelocity(query.Value(), ZHLN::FrameDt {0.5f});

            const auto* movedPosition = entities.Get<Position>(moving);
            const auto* stillPosition = entities.Get<Position>(still);
            const auto* risenPosition = entities.Get<Position>(rising);
            if (!ZHLN::Test::ExpectTrue(movedPosition != nullptr && stillPosition != nullptr && risenPosition != nullptr)) {
                return {};
            }
            ZHLN::Test::ExpectEq(movedPosition->x, 1.0f);
            ZHLN::Test::ExpectEq(movedPosition->z, -0.5f);
            ZHLN::Test::ExpectEq(stillPosition->x, 5.0f);
            ZHLN::Test::ExpectEq(risenPosition->y, 2.5f);
            return {};
        }

        std::expected<void, ZHLN::Test::TestFailure> optional_and_exclusion_terms() {
            auto world = ZHLN::Test::Scene::CreateLogicWorld();
            if (!ZHLN::Test::ExpectTrue(world.has_value())) {
                return {};
            }
            auto& entities = *(*world)->Entities();

            const ZHLN::Entity healed   = entities.Spawn(Health {.current = 50}, TagA {});
            const ZHLN::Entity excluded = entities.Spawn(Health {.current = 50}, TagA {}, TagB {});
            const ZHLN::Entity untagged = entities.Spawn(Health {.current = 50});

            auto query = ZHLN::Query<Health&, const TagA&, ZHLN::Without<TagB>>::From(entities);
            if (!ZHLN::Test::ExpectTrue(query.HasValue())) {
                return {};
            }
            HealTagged(query.Value(), ZHLN::FrameDt {0.016f});

            ZHLN::Test::ExpectEq(entities.Get<Health>(healed)->current, 55);
            ZHLN::Test::ExpectEq(entities.Get<Health>(excluded)->current, 50);
            ZHLN::Test::ExpectEq(entities.Get<Health>(untagged)->current, 50);
            return {};
        }

        std::expected<void, ZHLN::Test::TestFailure> lifecycle_spawn_attach_despawn() {
            auto world = ZHLN::Test::Scene::CreateLogicWorld();
            if (!ZHLN::Test::ExpectTrue(world.has_value())) {
                return {};
            }
            auto& entities = *(*world)->Entities();

            const ZHLN::Entity entity = entities.Spawn(Position {.x = 1.0f});
            if (!ZHLN::Test::ExpectTrue(entity.IsValid() && entities.IsAlive(entity))) {
                return {};
            }
            if (!ZHLN::Test::ExpectTrue(entities.Attach(entity, Velocity {.vx = 1.0f}) != nullptr)) {
                return {};
            }
            ZHLN::Test::ExpectTrue(entities.Get<Velocity>(entity) != nullptr);
            ZHLN::Test::ExpectTrue(entities.Detach<Velocity>(entity));
            ZHLN::Test::ExpectTrue(entities.Get<Velocity>(entity) == nullptr);

            entities.Despawn(entity);
            (*world)->Flush();
            ZHLN::Test::ExpectTrue(!entities.IsAlive(entity));
            return {};
        }
    };
};

} // namespace
