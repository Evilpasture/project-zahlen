// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#include "TestsFramework.hpp"
#include <Benchmark/Benchmark.hpp>
#include <Zahlen/COM/IEntityLifecycle.hpp>
#include <Zahlen/COM/IEventBus.hpp>
#include <Zahlen/COM/ILogger.hpp>
#include <Zahlen/COM/IServiceRegistry.hpp>
#include <Zahlen/COM/ISystemScheduler.hpp>
#include <Zahlen/COM/LogicWorldFactory.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace ZHLN::TestLogicWorldSupport {

struct PingEvent {
    uint32_t value = 0;
};

struct PongEvent {
    uint32_t value = 0;
};

static_assert(ZHLN::Event<PingEvent>);
static_assert(ZHLN::Event<PongEvent>);

} // namespace ZHLN::TestLogicWorldSupport

namespace {
using namespace ZHLN;
using Test::ExpectEq;
using Test::ExpectTrue;
auto Body(ISimulation& sim, DVec3 position = {0, 8, 0}) {
    return sim.CreateDynamicBody(Physics::Box {}, Physics::Pose {.position = position});
}
struct LogicWorldSuite {
    struct Tests {
        std::expected<void, ZHLN::Test::TestFailure> renderer_free_factory_validates_chain_and_configuration() {
            auto invalid = CreateLogicWorld(COM::InChain(PhysicsConfig {.maxBodies = 0}));
            ExpectTrue(!invalid);
            auto unsupported = CreateLogicWorld(COM::InChain(LogicWorldInfo {}));
            ExpectTrue(!unsupported);
            auto made = CreateLogicWorld();
            if (!ExpectTrue(made.has_value()))
                return {};
            const auto info = (*made)->GetInfo();
            ExpectEq(info.physics.maxBodies, PhysicsConfig {}.maxBodies);
            ExpectEq(info.activePhysicsBodies, uint32_t(0));
            ExpectTrue(!(*made)->Advance(0).HasValue());
            ExpectTrue(!(*made)->Advance(-1).HasValue());
            ExpectTrue(!(*made)->Advance(std::numeric_limits<float>::quiet_NaN()).HasValue());
            return {};
        }
        std::expected<void, ZHLN::Test::TestFailure> retained_capability_owns_world_and_real_body_motion() {
            auto made = CreateLogicWorld();
            if (!made)
                return std::unexpected(made.error());
            auto sim  = made->cast<ISimulation>();
            auto body = Body(*sim.Get());
            if (!ExpectTrue(body.HasValue()))
                return {};
            *made       = {}; // queried simulation retains engine-owned runtime
            auto before = sim->BodyPosition(body.Value());
            sim->Step(1.f / 30);
            auto after = sim->BodyPosition(body.Value());
            ExpectTrue(before.HasValue() && after.HasValue());
            if (before.HasValue() && after.HasValue())
                ExpectTrue(after.Value().y < before.Value().y);
            sim->DestroyBody(body.Value());
            ExpectTrue(!sim->BodyPosition(body.Value()).HasValue());
            return {};
        }
        std::expected<void, ZHLN::Test::TestFailure> typed_physics_replacement_detach_and_deferred_despawn_release_bodies() {
            auto made = CreateLogicWorld();
            if (!made)
                return std::unexpected(made.error());
            auto&      world    = *made->Get();
            auto*      entities = world.Entities();
            auto*      sim      = world.Simulation();
            const auto e        = entities->CreateEntity();
            auto       a        = Body(*sim);
            auto       b        = Body(*sim);
            if (!ExpectTrue(a.HasValue() && b.HasValue()))
                return {};
            ExpectTrue(entities->Attach(e, Components::DynamicBodyComponent {.bodyID = a.Value()}) != nullptr);
            ExpectTrue(entities->Attach(e, Components::DynamicBodyComponent {.bodyID = b.Value()}) != nullptr);
            ExpectTrue(!sim->BodyPosition(a.Value()).HasValue());
            ExpectTrue(entities->Detach<Components::DynamicBodyComponent>(e));
            ExpectTrue(!sim->BodyPosition(b.Value()).HasValue());
            auto c = Body(*sim);
            if (!c.HasValue())
                return {};
            entities->Attach(e, Components::DynamicBodyComponent {.bodyID = c.Value()});
            const auto child = entities->CreateEntity();
            entities->Attach(child, Components::HierarchyComponent {.parent = e});
            entities->Despawn(e);
            ExpectTrue(entities->IsAlive(e));
            world.Flush();
            ExpectTrue(!entities->IsAlive(e));
            ExpectTrue(!entities->IsAlive(child));
            ExpectTrue(!sim->BodyPosition(c.Value()).HasValue());
            return {};
        }
        std::expected<void, ZHLN::Test::TestFailure> layout_rejection_and_dynamic_storage_do_not_expose_native_components() {
            auto made = CreateLogicWorld();
            if (!made)
                return std::unexpected(made.error());
            auto*      e      = (*made)->Entities();
            auto       entity = e->CreateEntity();
            const auto name   = IEntities::ComponentName<Components::DynamicBodyComponent>();
            ExpectTrue(e->Attach(entity, name, sizeof(Components::DynamicBodyComponent), alignof(Components::DynamicBodyComponent), 0) == nullptr);
            ExpectTrue(e->Attach(entity, "DynamicBodyComponent", sizeof(Components::DynamicBodyComponent), alignof(Components::DynamicBodyComponent),
                                    Reflect::LayoutHash<Components::DynamicBodyComponent>()) == nullptr);
            ExpectTrue(e->Attach(entity, Components::DecalComponent {}) == nullptr);
            ExpectTrue(e->Attach(entity, Components::CSGCutterComponent {}) == nullptr);
            ExpectTrue(e->Attach(entity, Components::EnvironmentMapComponent {}) == nullptr);
            auto* value = static_cast<uint64_t*>(e->Attach(entity, "bench.counter", 8, 8, 0));
            if (ExpectTrue(value != nullptr))
                *value = 42;
            auto* fetched = static_cast<uint64_t*>(e->Get(entity, "bench.counter"));
            if (ExpectTrue(fetched != nullptr))
                ExpectEq(*fetched, uint64_t(42));
            const auto benchView = e->EntitiesWithView("bench.counter");
            ExpectTrue(static_cast<bool>(benchView) && benchView->Items().size == size_t(1));
            ExpectTrue(e->Detach(entity, "bench.counter"));
            (*made)->Clear();
            ExpectTrue(!e->IsAlive(entity));
            return {};
        }
        std::expected<void, ZHLN::Test::TestFailure> per_world_dynamic_schema_is_isolated_across_worlds() {
            constexpr std::string_view kSharedName = "logic_world.isolated_dynamic";
            {
                auto worldA = CreateLogicWorld();
                if (!worldA)
                    return std::unexpected(worldA.error());
                auto*      e  = (*worldA)->Entities();
                const auto id = e->CreateEntity();
                auto*      p  = static_cast<uint64_t*>(e->Attach(id, kSharedName, sizeof(uint64_t), alignof(uint64_t), 0x1111ULL));
                if (!ExpectTrue(p != nullptr))
                    return {};
                *p = 0xCAFEBABEULL;
                // Same world rejects conflicting layout for the same name.
                ExpectTrue(e->Attach(id, kSharedName, 32, 8, 0x2222ULL) == nullptr);
                auto* got = static_cast<uint64_t*>(e->Get(id, kSharedName));
                if (ExpectTrue(got != nullptr))
                    ExpectEq(*got, uint64_t(0xCAFEBABEULL));
            }
            {
                auto worldB = CreateLogicWorld();
                if (!worldB)
                    return std::unexpected(worldB.error());
                auto*      e  = (*worldB)->Entities();
                const auto id = e->CreateEntity();
                // Separate world owns an independent Registry schema and accepts
                // a different size/layoutHash under the same dynamic name.
                auto* p = static_cast<uint64_t*>(e->Attach(id, kSharedName, 32, 8, 0x2222ULL));
                if (!ExpectTrue(p != nullptr))
                    return {};
                p[0] = 0x12345678ULL;
                p[3] = 0x87654321ULL;
                ExpectTrue(e->Attach(id, kSharedName, sizeof(uint64_t), alignof(uint64_t), 0x1111ULL) == nullptr);
                auto* got = static_cast<uint64_t*>(e->Get(id, kSharedName));
                if (ExpectTrue(got != nullptr)) {
                    ExpectEq(got[0], uint64_t(0x12345678ULL));
                    ExpectEq(got[3], uint64_t(0x87654321ULL));
                }
            }
            return {};
        }
        std::expected<void, ZHLN::Test::TestFailure> real_benchmark_preserves_sizing_sync_history_reset_and_reinitialization() {
            Bench::LogicBenchmark benchmark;
            benchmark.Step(1.f / 60);
            ExpectEq(benchmark.GetMetrics().totalTicks, uint64_t(0));
            if (!ExpectTrue(benchmark.Initialize(64, PhysicsConfig {.maxBodies = 1})))
                return {};
            auto*      world = benchmark.GetWorld();
            const COM::InterfaceID unknownId {.high = 0xDEADBEEF00000001ULL, .low = 0xCAFEBABE00000002ULL};
            ExpectTrue(world->Borrow(unknownId) == nullptr);
            COM::InterfaceID drifted = COM::InterfaceIdOf<IEntities>();
            drifted.low ^= 1ULL;
            ExpectTrue(world->Borrow(drifted) == nullptr);
            ExpectTrue(world->Borrow<IEntities>() != nullptr);
            ExpectTrue(world->Borrow<IEntities>() == world->Entities());
            const auto info  = world->GetInfo();
            ExpectTrue(info.physics.maxBodies >= 64 + Bench::LogicBenchmark::kBodyReserve);
            ExpectTrue(info.physics.maxBodyPairs >= 4 * (64 + Bench::LogicBenchmark::kBodyReserve));
            auto entities = world->Entities()->EntitiesWith<Components::TransformComponent>();
            ExpectEq(entities.size(), size_t(64));
            if (entities.empty())
                return {};
            const auto first  = entities.front();
            const auto before = world->Entities()->Get<Components::TransformComponent>(first)->position.y;
            benchmark.Step(1.f / 60);
            auto after = world->Entities()->Get<Components::TransformComponent>(first)->position.y;
            ExpectTrue(after < before);
            for (size_t i = 1; i < 270; ++i)
                benchmark.Step(1.f / 60);
            ExpectEq(benchmark.GetMetrics().totalTicks, uint64_t(270));
            ExpectEq(benchmark.GetMetrics().entityCount, size_t(64));
            ExpectEq(benchmark.GetTickHistory().size(), Bench::LogicBenchmark::kHistoryCapacity);
            ExpectTrue(std::isfinite(benchmark.GetMetrics().avgTickTimeMs));
            ExpectTrue(benchmark.GetMetrics().maxTickTimeMs >= benchmark.GetMetrics().minTickTimeMs);
            benchmark.Reset();
            ExpectTrue(!benchmark.HasWorld());
            ExpectTrue(benchmark.GetTickHistory().empty());
            ExpectTrue(benchmark.Initialize(0));
            benchmark.SpawnWorkload(100000);
            ExpectEq(benchmark.GetMetrics().entityCount, size_t(959)); // floor occupies one of 960 available slots
            benchmark.Step(1.f / 60);
            ExpectEq(benchmark.GetMetrics().totalTicks, uint64_t(1));
            return {};
        }

        std::expected<void, ZHLN::Test::TestFailure> capabilities_stages_events_services_and_cleanup_callbacks() {
            using TestLogicWorldSupport::PingEvent;
            using TestLogicWorldSupport::PongEvent;

            struct Trace {
                std::vector<uint8_t> order;
                uint32_t             fixedCount        = 0;
                uint32_t             seenPing          = 0;
                bool                 actionsAlwaysPresent = true;
                bool                 audioAlwaysPresent   = true;
                bool                 actionsAnswerFalse   = true;
                bool                 nullCapsSurviveChurn = true;
                bool                 contextComplete      = true;
                uint32_t             resetCount        = 0;
                uint32_t             destroyCount      = 0;
            } trace {};
            struct CleanupLog {
                std::vector<Entity> retired;
                uint32_t            clearAllCount = 0;
            } cleanup {};

            auto made = CreateLogicWorld();
            if (!ExpectTrue(made.has_value()))
                return {};
            auto& world     = **made;
            auto* entities  = world.Entities();
            auto* lifecycle = world.EntityLifecycle();
            auto* services  = world.Services();
            auto* scheduler = world.Scheduler();
            auto* events    = world.Events();
            auto* logger    = world.Borrow<ILogger>();
            if (!ExpectTrue(entities != nullptr && lifecycle != nullptr && services != nullptr &&
                            scheduler != nullptr && events != nullptr && logger != nullptr)) {
                return {};
            }

            // QueryInterface / Ref::cast resolves the added capabilities.
            ExpectTrue(made->cast<IEntityLifecycle>().Get() != nullptr);
            ExpectTrue(made->cast<IServiceRegistry>().Get() != nullptr);
            ExpectTrue(made->cast<IEventBus>().Get() != nullptr);
            auto retainedScheduler = made->cast<ISystemScheduler>();
            ExpectTrue(retainedScheduler.Get() != nullptr);

            // Service registry registration, query, and owner teardown.
            const uint8_t serviceOwner = 0;
            const auto    regService   = services->Register<ILogger>(logger, &serviceOwner);
            ExpectTrue(regService.HasValue());
            ExpectTrue(services->Has<ILogger>());
            ExpectTrue(services->Query<ILogger>().Get() == logger);
            services->UnregisterOwner(&serviceOwner);
            ExpectTrue(!services->Has<ILogger>());

            // Render stage is unavailable on standalone LogicWorld; Update cannot request simulation.
            const auto noop = +[](System::ContextChain, void*) noexcept {};
            const auto renderRes = scheduler->RegisterSystem(System::Spec {
                .name  = "logic.render_probe",
                .stage = System::Stage::Render,
                .run   = noop,
            });
            ExpectTrue(!renderRes.HasValue());
            if (!renderRes.HasValue()) {
                ExpectEq(renderRes.Error(), System::Error::UnsupportedStage);
            }
            ExpectEq(scheduler->SystemCount(System::Stage::Render), uint32_t(0));

            const auto badSimRes = scheduler->RegisterSystem(System::Spec {
                .name           = "logic.update_sim_probe",
                .stage          = System::Stage::Update,
                .run            = noop,
                .usesSimulation = true,
            });
            ExpectTrue(!badSimRes.HasValue());
            if (!badSimRes.HasValue()) {
                ExpectEq(badSimRes.Error(), System::Error::InvalidArgument);
            }

            // PrePhysics -> FixedStep (with simulation) -> Update ordering + event bus.
            static constexpr std::array<System::EventAccess, 2> kPreEvents = {
                System::ReadEvent<PingEvent>(),
                System::WriteEvent<PongEvent>(),
            };
            const uint8_t sysOwner = 0;
            const auto    preTok   = scheduler->RegisterSystem(System::Spec {
                .name          = "logic.pre",
                .stage         = System::Stage::PrePhysics,
                .eventAccesses = COM::Span<const System::EventAccess>(kPreEvents.data(), kPreEvents.size()),
                .run           = +[](System::ContextChain chain, void* raw) noexcept {
                    auto* t = static_cast<Trace*>(raw);
                    (void)System::DispatchContext(chain, [&](const System::RunContext& ctx) noexcept {
                        t->order.push_back(1);
                        // A standalone world has no input device and no audio
                        // device, but it still hands its systems a usable reader
                        // and a usable post rather than nullptr: a system asks
                        // its context for a capability and gets an answer, and
                        // "there is no action map bound" is that answer.
                        t->actionsAlwaysPresent &= (ctx.actions != nullptr);
                        t->audioAlwaysPresent &= (ctx.audio != nullptr);
                        t->actionsAnswerFalse &= !ctx.actions->HasActionMap("no.such.map");
                        // These are single objects the world owns for the whole
                        // process, so their reference count is not a real one and
                        // must never reach zero: Implements::Release deletes the
                        // object when it does, and deleting a static object is
                        // undefined behaviour. RunContext lends the reader as a
                        // const pointer, so a system cannot normally reach the
                        // mutable IObject surface at all -- the const_cast below
                        // is this test doing exactly that, to prove that even
                        // code which does reach it cannot destroy them.
                        auto* const mutableActions = const_cast<IActionReader*>(ctx.actions);
                        for (int i = 0; i < 64; ++i) {
                            mutableActions->AddRef();
                            ctx.audio->AddRef();
                        }
                        for (int i = 0; i < 128; ++i) {
                            mutableActions->Release();
                            ctx.audio->Release();
                        }
                        t->nullCapsSurviveChurn &= (ctx.actions != nullptr && ctx.audio != nullptr);
                        t->nullCapsSurviveChurn &= !ctx.actions->HasActionMap("no.such.map");
                        t->nullCapsSurviveChurn &= !ctx.audio->Initialized();
                        t->contextComplete &= (ctx.logger != nullptr && ctx.services != nullptr && ctx.events != nullptr);
                        if (const auto pings = ctx.events->Read<PingEvent>(); pings.HasValue()) {
                            for (size_t i = 0; i < pings.Value().size; ++i) {
                                t->seenPing += pings.Value()[i].value;
                            }
                        }
                        (void)ctx.events->Publish(PongEvent {.value = 11});
                    });
                },
                .userdata = &trace,
                .reset    = +[](void* raw) noexcept { ++static_cast<Trace*>(raw)->resetCount; },
                .destroy  = +[](void* raw) noexcept { ++static_cast<Trace*>(raw)->destroyCount; },
                .ownerTag = COM::OwnerTag(&sysOwner),
            });
            const auto fixedTok = scheduler->RegisterSystem(System::Spec {
                .name           = "logic.fixed",
                .stage          = System::Stage::FixedStep,
                .run            = +[](System::ContextChain chain, void* raw) noexcept {
                    auto* t = static_cast<Trace*>(raw);
                    (void)System::DispatchContext(chain, [&](const System::RunContext& ctx) noexcept {
                        t->order.push_back(2);
                        ++t->fixedCount;
                        t->actionsAlwaysPresent &= (ctx.actions != nullptr);
                        t->audioAlwaysPresent &= (ctx.audio != nullptr);
                        t->contextComplete &= (ctx.simulation != nullptr);
                    });
                },
                .userdata       = &trace,
                .usesSimulation = true,
                .ownerTag       = COM::OwnerTag(&sysOwner),
            });
            const auto updateTok = scheduler->RegisterSystem(System::Spec {
                .name  = "logic.update",
                .stage = System::Stage::Update,
                .run   = +[](System::ContextChain chain, void* raw) noexcept {
                    auto* t = static_cast<Trace*>(raw);
                    (void)System::DispatchContext(chain, [&](const System::RunContext& ctx) noexcept {
                        t->order.push_back(3);
                        t->actionsAlwaysPresent &= (ctx.actions != nullptr);
                        t->audioAlwaysPresent &= (ctx.audio != nullptr);
                        t->contextComplete &= (ctx.commands != nullptr);
                    });
                },
                .userdata          = &trace,
                .usesCommandBuffer = true,
                .ownerTag          = COM::OwnerTag(&sysOwner),
            });
            if (!ExpectTrue(preTok.HasValue() && fixedTok.HasValue() && updateTok.HasValue())) {
                return {};
            }

            ExpectTrue(events->Publish(PingEvent {.value = 7}).HasValue());
            const std::array<Mat4x4, 1> pose {Mat4x4::Identity()};
            world.Simulation()->QueueKinematicPose(0, COM::Span<const Mat4x4>(pose.data(), pose.size()));

            ExpectTrue(world.Advance(2.0f / 60.0f).HasValue());
            ExpectEq(trace.fixedCount, uint32_t(2));
            ExpectEq(trace.seenPing, uint32_t(7));
            // The context a system receives is complete on a world with no
            // devices at all: capabilities are present and answer, rather than
            // being absent and forcing every system to test for null.
            ExpectTrue(trace.actionsAlwaysPresent && trace.audioAlwaysPresent && trace.contextComplete);
            ExpectTrue(trace.actionsAnswerFalse);
            // Churning the reference count of a null capability must not have
            // destroyed it, so the same world still runs and still answers.
            ExpectTrue(trace.nullCapsSurviveChurn);
            ExpectEq(trace.order.size(), size_t(4));
            if (trace.order.size() == 4) {
                ExpectEq(trace.order[0], uint8_t(1));
                ExpectEq(trace.order[1], uint8_t(2));
                ExpectEq(trace.order[2], uint8_t(2));
                ExpectEq(trace.order[3], uint8_t(3));
            }
            events->SwapBuffers();
            const auto pongs = events->Read<PongEvent>();
            ExpectTrue(pongs.HasValue() && pongs.Value().size == size_t(1));
            if (pongs.HasValue() && pongs.Value().size == 1) {
                ExpectEq(pongs.Value()[0].value, uint32_t(11));
            }

            // IEntityLifecycle callbacks & built-in TickLifespans retirement.
            ExpectTrue(!lifecycle->AddCleanupCallback(nullptr, nullptr).HasValue());
            const auto cbTok = lifecycle->AddCleanupCallback(
                +[](void* raw, COM::Span<const Entity> pending, bool clearAll) noexcept {
                    auto* log = static_cast<CleanupLog*>(raw);
                    if (clearAll) {
                        ++log->clearAllCount;
                    } else {
                        for (size_t i = 0; i < pending.size; ++i) {
                            log->retired.push_back(pending[i]);
                        }
                    }
                },
                &cleanup
            );
            if (!ExpectTrue(cbTok.HasValue())) {
                return {};
            }

            const Entity ephemeral = entities->CreateEntity();
            ExpectTrue(entities->Attach(ephemeral, Components::LifespanComponent {.remaining = 0.01f, .total = 0.01f}) != nullptr);
            ExpectTrue(world.Advance(1.0f / 60.0f).HasValue());
            ExpectTrue(!entities->IsAlive(ephemeral));
            ExpectEq(cleanup.retired.size(), size_t(1));
            if (!cleanup.retired.empty()) {
                ExpectTrue(cleanup.retired[0] == ephemeral);
            }

            // Clear notifies with clearAll=true, resets system state, and resets the fixed accumulator.
            trace.fixedCount = 0;
            ExpectTrue(world.Advance(0.5f / 60.0f).HasValue());
            ExpectEq(trace.fixedCount, uint32_t(0));
            world.Clear();
            ExpectEq(cleanup.clearAllCount, uint32_t(1));
            ExpectEq(trace.resetCount, uint32_t(1));
            ExpectTrue(world.Advance(0.5f / 60.0f).HasValue());
            ExpectEq(trace.fixedCount, uint32_t(0));

            lifecycle->RemoveCleanupCallback(cbTok.Value());
            world.Clear();
            ExpectEq(cleanup.clearAllCount, uint32_t(1));

            // Surviving Ref<ISystemScheduler> detaches cleanly when LogicWorld is destroyed.
            *made = {};
            ExpectEq(trace.destroyCount, uint32_t(1));
            ExpectEq(retainedScheduler->SystemCount(System::Stage::Update), uint32_t(0));
            ExpectTrue(!retainedScheduler->RegisterSystem(System::Spec {
                .name  = "logic.after_detach",
                .stage = System::Stage::Update,
                .run   = noop,
            }).HasValue());
            return {};
        }
    };
};
} // namespace
