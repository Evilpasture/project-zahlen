// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "TestsFramework.hpp"
#include "helpers/TestScene.hpp"

#include <ECS/Query.hpp>
#include <ECS/ScopedSystem.hpp>
#include <Zahlen/COM/EngineFactory.hpp>
#include <Zahlen/COM/IAssetImporter.hpp>
#include <Zahlen/COM/IAssetImporters.hpp>
#include <Zahlen/COM/IAssetLibrary.hpp>
#include <Zahlen/COM/ICommandBuffer.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/IEntityLifecycle.hpp>
#include <Zahlen/COM/IEventBus.hpp>
#include <Zahlen/COM/IFramePipeline.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/COM/IServiceRegistry.hpp>
#include <Zahlen/COM/ISimulation.hpp>
#include <Zahlen/COM/ISystemScheduler.hpp>
#include <Zahlen/COM/LogicWorldFactory.hpp>
#include <Zahlen/Core/Reflection/Callable.hpp>
#include <Zahlen/ECS/ComponentSlice.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/HostAssets.hpp>
#include <Zahlen/Input/Input.hpp>
#include <Zahlen/Render/RenderComponents.hpp>

#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>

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

struct BigBlob {
    std::byte bytes[4096];
};

struct DamageEvent {
    Entity  target {};
    int32_t amount = 0;
};

struct alignas(32) SimdEvent {
    float lane[8] {};
};

struct OrderLog {
    std::vector<std::string> entries;
    float                    lastDt         = -1.0f;
    uint64_t                 lastFrameIndex = 0;
};

void IntegrateVelocity(const COM::System::RunContext* ctx, void*) noexcept {
    const float dt = ctx->dt;
    COM::Query<const Velocity&, Components::TransformComponent&>::FromSliceSpan(ctx->slices).Each(
        [dt](const Velocity& v, Components::TransformComponent& t) noexcept {
            t.position.x += v.vx * dt;
            t.position.y += v.vy * dt;
            t.position.z += v.vz * dt;
        }
    );
}

void RecordBeforeTransform(const COM::System::RunContext* ctx, void* userdata) noexcept {
    auto* log = static_cast<OrderLog*>(userdata);
    log->entries.emplace_back("before_transform");
    log->lastDt         = ctx->dt;
    log->lastFrameIndex = ctx->frameIndex;
}

void RecordAfterTransform(const COM::System::RunContext* ctx, void* userdata) noexcept {
    auto* log    = static_cast<OrderLog*>(userdata);
    const auto q = COM::Query<const Components::WorldTransformComponent&>::FromSliceSpan(ctx->slices);
    log->entries.emplace_back("after_transform:" + std::to_string(q.Count()));
}

void IndependentTagA(const COM::System::RunContext* ctx, void*) noexcept {
    COM::Query<TagA&>::FromSliceSpan(ctx->slices).Each([](TagA& a) noexcept { a.id += 1; });
}

void IndependentTagB(const COM::System::RunContext* ctx, void*) noexcept {
    COM::Query<TagB&>::FromSliceSpan(ctx->slices).Each([](TagB& b) noexcept { b.id += 10; });
}

struct MemberPlugin {
    uint32_t ticks = 0;
    uint32_t hits  = 0;

    void Tick(const COM::System::RunContext& ctx) noexcept {
        ++ticks;
        const auto              q      = COM::Query<const Position&, Health&>::FromSliceSpan(ctx.slices);
        COM::IEventBus* events = ctx.events;
        const auto              reader = events->Read<DamageEvent>();
        if (!reader.HasValue()) {
            return;
        }
        const auto span = reader.Value();
        for (size_t i = 0; i < span.size; ++i) {
            const DamageEvent& ev = span.data[i];
            (void)q.Visit(ev.target, [&](const Position&, Health& h) noexcept {
                h.current -= ev.amount;
                ++hits;
            });
            SimdEvent out {};
            out.lane[0] = static_cast<float>(ev.amount);
            out.lane[7] = static_cast<float>(ticks);
            (void)events->Publish(out);
        }
    }

    static void Run(const COM::System::RunContext* ctx, void* userdata) noexcept {
        static_cast<MemberPlugin*>(userdata)->Tick(*ctx);
    }
};

// Shared public vocabulary & unified CallableInspector checks.
static_assert(std::is_same_v<ZHLN::ECS::ComponentSlice, ZHLN::COM::ComponentSlice>);
static_assert(ZHLN::Reflect::CallableInspector<&MemberPlugin::Tick>::isMemberFunction);
static_assert(!ZHLN::Reflect::CallableInspector<&MemberPlugin::Tick>::isConstMember);
static_assert(std::is_same_v<ZHLN::Reflect::CallableInspector<&MemberPlugin::Tick>::ObjectType, MemberPlugin>);
static_assert(ZHLN::Reflect::CallableInspector<&MemberPlugin::Tick>::ParameterCount() == 1);
static_assert(ZHLN::Reflect::CallableInspector<&MemberPlugin::Tick>::Name() == "MemberPlugin");

struct CommandTestState {
    Entity               existingTarget {};
    Entity               despawnTarget {};
    COM::ICommandBuffer* leakedPtr       = nullptr;
    uint32_t             spawnBurstCount = 0;
    bool                 emitBigBurst    = false;
    bool                 executed        = false;
};

void CommandSystem(const COM::System::RunContext* ctx, void* userdata) noexcept {
    auto*                        state = static_cast<CommandTestState*>(userdata);
    COM::ICommandBuffer* cmds = ctx->commands;
    state->executed  = true;
    state->leakedPtr = cmds;
    if (state->existingTarget.IsValid()) {
        (void)cmds->Attach<Health>(state->existingTarget, Health {.current = 42, .max = 50});
        cmds->Detach<Velocity>(state->existingTarget);
    }
    if (state->despawnTarget.IsValid()) {
        cmds->Despawn(state->despawnTarget);
    }
    for (uint32_t i = 0; i < state->spawnBurstCount; ++i) {
        (void)cmds->Spawn(Position {.x = static_cast<float>(i), .y = 1.0f, .z = 2.0f}, TagA {.id = 100u + i});
    }
    if (state->emitBigBurst) {
        // 80 * 4096 B = 320 KiB > EntityCommandBuffer::DefaultArenaCapacity (256 KiB).
        BigBlob blob {};
        blob.bytes[0]    = std::byte {0xAB};
        blob.bytes[4095] = std::byte {0xCD};
        for (uint32_t i = 0; i < 80; ++i) {
            (void)cmds->Spawn(blob);
        }
    }
}

struct BusyAttemptState {
    COM::ISystemScheduler* scheduler          = nullptr;
    uint64_t               selfToken          = 0;
    bool                   addRejectedBusy    = false;
    bool                   removeRejectedBusy = false;
    bool                   swapWasBlocked     = false;
};

void DummyNoop(const COM::System::RunContext*, void*) noexcept {}

void MidGraphGuardSystem(const COM::System::RunContext* ctx, void* userdata) noexcept {
    auto* state = static_cast<BusyAttemptState*>(userdata);
    if (state->scheduler != nullptr) {
        const auto add = state->scheduler->RegisterSystem(COM::System::Spec {
            .name = "Ergonomics::LateSystem",
            .run  = &DummyNoop,
        });
        state->addRejectedBusy    = (!add.HasValue() && add.Error() == COM::System::Error::SchedulerBusy);
        state->removeRejectedBusy = !state->scheduler->UnregisterSystem(state->selfToken);
    }
    if (ctx->events != nullptr) {
        COM::IEventBus* bus = ctx->events;
        const DamageEvent       marker {.target = {}, .amount = 99};
        (void)bus->Publish(marker);
        // Must be ignored while the graph is executing so sibling fibers' read
        // buffers stay immutable for the whole frame.
        ctx->events->SwapBuffers();
        const auto readNow   = bus->Read<DamageEvent>();
        state->swapWasBlocked = (readNow.HasValue() && readNow.Value().size == 0);
    }
}

struct RenderCounterState {
    std::atomic<uint32_t> count {0};
};

void RenderStageSystem(const COM::System::RunContext*, void* userdata) noexcept {
    static_cast<RenderCounterState*>(userdata)->count.fetch_add(1, std::memory_order::relaxed);
}

class SimulationSeamImporter final : public COM::Implements<SimulationSeamImporter, COM::IAssetImporter> {
  public:
    COM::ISimulation* lastSimulation = nullptr;
    uint32_t          calls          = 0;

    auto FormatName() const noexcept -> COM::StringView override {
        return COM::StringView("seamtest");
    }

    auto LoadFromBytes(
        COM::IAssetFileProvider*,
        COM::IAssetLibrary*,
        COM::IGraphicsDevice* graphics,
        COM::ISimulation*     simulation,
        COM::Span<const std::byte>,
        COM::StringView,
        const COM::ChainInNode*
    ) noexcept -> COM::Result<uint64_t, COM::AssetImportError> override {
        if (graphics == nullptr) {
            return COM::AssetImportError::InvalidArgument;
        }
        ++calls;
        lastSimulation = simulation;
        if (simulation == nullptr) {
            return COM::AssetImportError::InvalidArgument;
        }
        const FVec3    verts[3] {{0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}};
        const uint32_t idx[3] {0, 1, 2};
        const auto     shape = simulation->CreateTriangleMeshShape(COM::Span<const FVec3>(verts, 3), COM::Span<const uint32_t>(idx, 3));
        if (!shape.HasValue()) {
            return COM::AssetImportError::InvalidArgument;
        }
        simulation->DestroyTriangleMeshShape(shape.Value());
        return uint64_t {0x5EA11ULL};
    }

    auto LoadFromVirtualPath(
        COM::IAssetFileProvider*,
        COM::IAssetLibrary*,
        COM::IGraphicsDevice* graphics,
        COM::ISimulation*     simulation,
        COM::StringView,
        const COM::ChainInNode*
    ) noexcept -> COM::Result<uint64_t, COM::AssetImportError> override {
        if (graphics == nullptr) {
            return COM::AssetImportError::InvalidArgument;
        }
        ++calls;
        lastSimulation = simulation;
        return uint64_t {0x5EA12ULL};
    }

    void UnloadTextures(COM::IGraphicsDevice*) noexcept override {}
};

} // namespace ZHLN::TestPluginErgonomics

namespace {

struct COMPluginErgonomicsTestSuite {
    struct Tests {
        std::expected<void, ZHLN::Test::TestFailure> part_a_dense_slice_and_query_zero_copy() {
            using namespace ZHLN;
            using namespace ZHLN::TestPluginErgonomics;
            using Test::ExpectEq;
            using Test::ExpectFalse;
            using Test::ExpectTrue;

            auto created = Test::Scene::CreateHeadlessEngine("COM Slice/Query");
            if (!ExpectTrue(created.has_value()))
                return {};
            auto                   engine = std::move(*created);
            COM::IEntities* entities = engine->Entities();
            if (!ExpectTrue(static_cast<bool>(entities)))
                return {};

            // Unknown consumer pool yields an empty, valid slice.
            const auto emptySlice = entities->Slice<const Position>();
            ExpectTrue(emptySlice.HasValue());
            ExpectEq(emptySlice.Value().count, 0u);
            ExpectEq(emptySlice.Value().stride, static_cast<uint32_t>(sizeof(Position)));

            // Populate mismatched sizes so multi-component Query chooses the smallest driver.
            std::vector<Entity> posOnly;
            for (int i = 0; i < 16; ++i) {
                Entity e = entities->CreateEntity();
                (void)entities->Attach(e, Position {.x = static_cast<float>(i), .y = 0.0f, .z = 0.0f});
                posOnly.push_back(e);
            }
            Entity both[3] {};
            for (int i = 0; i < 3; ++i) {
                both[i] = posOnly[static_cast<size_t>(i * 4 + 1)];
                (void)entities->Attach(both[i], Velocity {.vx = 2.0f, .vy = 3.0f, .vz = 0.0f});
                (void)entities->Attach(both[i], Health {.current = 50 + i * 10, .max = 100});
            }
            Entity velOnly = entities->CreateEntity();
            (void)entities->Attach(velOnly, Velocity {.vx = 9.0f, .vy = 9.0f, .vz = 9.0f});

            // 1-component fast path.
            auto q1 = COM::Query<const Position&>::From(*entities);
            if (!ExpectTrue(q1.HasValue()))
                return {};
            ExpectEq(q1.Value().Count(), size_t {16});

            // 3-component mutation over raw contiguous buffers.
            auto q3 = COM::Query<Position&, const Velocity&, const Health&>::From(*entities);
            if (!ExpectTrue(q3.HasValue()))
                return {};
            ExpectEq(q3.Value().Count(), size_t {3});
            ExpectFalse(q3.Value().Empty());
            ExpectTrue(q3.Value().Contains(both[0]));
            ExpectFalse(q3.Value().Contains(posOnly[0]));
            ExpectFalse(q3.Value().Contains(velOnly));

            // Stale generation must fail FindDenseIndex.
            Entity stale = both[0];
            stale.generation += 1;
            ExpectFalse(q3.Value().Contains(stale));

            uint32_t visited = 0;
            q3.Value().Each([&](Entity e, Position& p, const Velocity& v, const Health& h) noexcept {
                ++visited;
                ExpectTrue(e.IsValid());
                ExpectTrue(h.max == 100);
                p.x += v.vx * 10.0f;
                p.y += v.vy * 10.0f;
            });
            ExpectEq(visited, 3u);

            const auto* updated = entities->Get<Position>(both[1]);
            ExpectTrue(updated != nullptr);
            if (updated != nullptr) {
                ExpectTrue(std::fabs(updated->x - 25.0f) < 1e-4f);
                ExpectTrue(std::fabs(updated->y - 30.0f) < 1e-4f);
            }

            // Schema drift rejected with LayoutMismatch.
            const auto badHash = entities->Slice(
                Reflect::CanonicalTypeName<Position>(), sizeof(Position), alignof(Position), Reflect::LayoutHash<Position>() ^ 0xFFULL, false
            );
            ExpectTrue(!badHash.HasValue() && badHash.Error() == COM::Error::LayoutMismatch);

            // Read-only published component rejects writable slice, allows const slice.
            const auto roWrite = entities->Slice<Components::AudioSourceComponent>();
            ExpectTrue(!roWrite.HasValue() && roWrite.Error() == COM::Error::InvalidArgument);
            const auto roRead = entities->Slice<const Components::AudioSourceComponent>();
            ExpectTrue(roRead.HasValue() && roRead.Value().readOnly);

            // LogicWorld also supports Slice cleanly.
            auto logic = COM::CreateLogicWorld();
            if (ExpectTrue(logic.has_value())) {
                COM::IEntities* le = (*logic)->Entities();
                Entity                  e = le->CreateEntity();
                (void)le->Attach(e, Position {.x = 7.0f, .y = 8.0f, .z = 9.0f});
                auto lq = COM::Query<const Position&>::From(*le);
                ExpectTrue(lq.HasValue() && lq.Value().Count() == 1);
            }
            return {};
        }

        std::expected<void, ZHLN::Test::TestFailure> part_b_scheduler_ordering_hazards_and_scoped_raii() {
            using namespace ZHLN;
            using namespace ZHLN::TestPluginErgonomics;
            using Test::ExpectEq;
            using Test::ExpectFalse;
            using Test::ExpectTrue;

            auto created = Test::Scene::CreateHeadlessEngine("COM Scheduler");
            if (!ExpectTrue(created.has_value()))
                return {};
            auto                   engine    = std::move(*created);
            COM::ISystemScheduler* scheduler = engine->Scheduler();
            COM::IEntities*        entities  = engine->Entities();
            COM::IFramePipeline*   pipeline  = engine->Borrow<COM::IFramePipeline>();
            if (!ExpectTrue(scheduler != nullptr && entities != nullptr && pipeline != nullptr))
                return {};

            // Core TransformSystem anchor is discoverable.
            ExpectTrue(scheduler->HasSystem(COM::System::Stage::Update, "TransformSystem"));
            const uint32_t baseUpdateCount = scheduler->SystemCount(COM::System::Stage::Update);
            const uint32_t baseRenderCount = scheduler->SystemCount(COM::System::Stage::Render);

            Entity mover = entities->CreateEntity();
            (void)entities->Attach(mover, Components::TransformComponent {.position = {1.0f, 2.0f, 3.0f}});
            (void)entities->Attach(mover, Components::WorldTransformComponent {});
            (void)entities->Attach(mover, Velocity {.vx = 10.0f, .vy = 0.0f, .vz = -4.0f});

            Entity eA = entities->CreateEntity();
            (void)entities->Attach(eA, TagA {.id = 5});
            Entity eB = entities->CreateEntity();
            (void)entities->Attach(eB, TagB {.id = 7});

            OrderLog           orderLog {};
            RenderCounterState renderState {};

            static constexpr auto kMoveAccess  = COM::Query<const Velocity&, Components::TransformComponent&>::Accesses();
            static constexpr auto kWorldAccess = COM::Query<const Components::WorldTransformComponent&>::Accesses();
            static constexpr std::array kTagAAccess {COM::System::Write<TagA>()};
            static constexpr std::array kTagBAccess {COM::System::Write<TagB>()};

            {
                ScopedSystem sysMove;
                ScopedSystem sysBefore;
                ScopedSystem sysAfter;
                ScopedSystem sysA;
                ScopedSystem sysB;
                ScopedSystem sysRender;

                ExpectTrue(sysMove.Register(scheduler, COM::System::Spec {
                    .name      = "Ergonomics::Move",
                    .placement = COM::System::Placement::Before,
                    .anchor    = "TransformSystem",
                    .accesses  = COM::Span<const COM::System::ComponentAccess>(kMoveAccess.data(), kMoveAccess.size()),
                    .run       = &IntegrateVelocity,
                }).HasValue());
                ExpectTrue(sysBefore.Register(scheduler, COM::System::Spec {
                    .name      = "Ergonomics::Before",
                    .placement = COM::System::Placement::Before,
                    .anchor    = "TransformSystem",
                    .run       = &RecordBeforeTransform,
                    .userdata  = &orderLog,
                }).HasValue());
                ExpectTrue(sysAfter.Register(scheduler, COM::System::Spec {
                    .name      = "Ergonomics::After",
                    .placement = COM::System::Placement::After,
                    .anchor    = "TransformSystem",
                    .accesses  = COM::Span<const COM::System::ComponentAccess>(kWorldAccess.data(), kWorldAccess.size()),
                    .run       = &RecordAfterTransform,
                    .userdata  = &orderLog,
                }).HasValue());
                ExpectTrue(sysA.Register(scheduler, COM::System::Spec {
                    .name     = "Ergonomics::TagA",
                    .accesses = COM::Span<const COM::System::ComponentAccess>(kTagAAccess.data(), kTagAAccess.size()),
                    .run      = &IndependentTagA,
                }).HasValue());
                ExpectTrue(sysB.Register(scheduler, COM::System::Spec {
                    .name     = "Ergonomics::TagB",
                    .accesses = COM::Span<const COM::System::ComponentAccess>(kTagBAccess.data(), kTagBAccess.size()),
                    .run      = &IndependentTagB,
                }).HasValue());
                ExpectTrue(sysRender.Register(scheduler, COM::System::Spec {
                    .name     = "Ergonomics::Render",
                    .stage    = COM::System::Stage::Render,
                    .run      = &RenderStageSystem,
                    .userdata = &renderState,
                }).HasValue());

                ExpectEq(scheduler->SystemCount(COM::System::Stage::Update), baseUpdateCount + 5u);
                ExpectEq(scheduler->SystemCount(COM::System::Stage::Render), baseRenderCount + 1u);

                // Validation errors.
                const auto dup = scheduler->RegisterSystem(COM::System::Spec {.name = "Ergonomics::Move", .run = &DummyNoop});
                ExpectTrue(!dup.HasValue() && dup.Error() == COM::System::Error::DuplicateName);

                const auto missingAnchor = scheduler->RegisterSystem(COM::System::Spec {
                    .name      = "Ergonomics::Orphan",
                    .placement = COM::System::Placement::Before,
                    .anchor    = "NoSuchSystem",
                    .run       = &DummyNoop,
                });
                ExpectTrue(!missingAnchor.HasValue() && missingAnchor.Error() == COM::System::Error::AnchorNotFound);

                // Drifted layout hash fails at registration.
                COM::System::ComponentAccess badAcc = COM::System::Read<Velocity>();
                badAcc.layoutHash ^= 0x1ULL;
                const auto badDescRes = scheduler->RegisterSystem(COM::System::Spec {
                    .name     = "Ergonomics::BadHash",
                    .accesses = COM::Span<const COM::System::ComponentAccess>(&badAcc, 1),
                    .run      = &DummyNoop,
                });
                ExpectTrue(!badDescRes.HasValue() && badDescRes.Error() == COM::System::Error::ComponentLayoutMismatch);

                // Writable read-only published component rejected.
                const COM::System::ComponentAccess roAcc = COM::System::Write<Components::AudioSourceComponent>();
                const auto roRes = scheduler->RegisterSystem(COM::System::Spec {
                    .name     = "Ergonomics::WriteAudioSource",
                    .accesses = COM::Span<const COM::System::ComponentAccess>(&roAcc, 1),
                    .run      = &DummyNoop,
                });
                ExpectTrue(!roRes.HasValue() && roRes.Error() == COM::System::Error::ComponentNotAccessible);

                // Conflicting Read + Write same component rejected.
                const COM::System::ComponentAccess dupAcc[2] {COM::System::Read<TagA>(), COM::System::Write<TagA>()};
                const auto conflictRes = scheduler->RegisterSystem(COM::System::Spec {
                    .name     = "Ergonomics::Conflict",
                    .accesses = COM::Span<const COM::System::ComponentAccess>(dupAcc, 2),
                    .run      = &DummyNoop,
                });
                ExpectTrue(!conflictRes.HasValue() && conflictRes.Error() == COM::System::Error::ConflictingAccess);

                ExpectTrue(sysB.SetEnabled(false));

                ExpectTrue(pipeline->AdvanceFrame(0.5f).HasValue());
                ExpectTrue(pipeline->FinishFrame().HasValue());

                ExpectEq(orderLog.entries.size(), size_t {2});
                if (orderLog.entries.size() == 2) {
                    ExpectEq(orderLog.entries[0], std::string("before_transform"));
                    ExpectEq(orderLog.entries[1], std::string("after_transform:1"));
                }
                ExpectTrue(std::fabs(orderLog.lastDt - 0.5f) < 1e-4f);

                const auto* tf = entities->Get<Components::TransformComponent>(mover);
                const auto* wt = entities->Get<Components::WorldTransformComponent>(mover);
                ExpectTrue(tf != nullptr && wt != nullptr);
                if (tf != nullptr && wt != nullptr) {
                    ExpectTrue(std::fabs(tf->position.x - 6.0f) < 1e-4f);
                    ExpectTrue(std::fabs(tf->position.z - 1.0f) < 1e-4f);
                    ExpectTrue(std::fabs(wt->world[0, 3] - 6.0f) < 1e-4f);
                    ExpectTrue(std::fabs(wt->world[2, 3] - 1.0f) < 1e-4f);
                }
                ExpectEq(entities->Get<TagA>(eA)->id, 6u);
                ExpectEq(entities->Get<TagB>(eB)->id, 7u);
                ExpectEq(renderState.count.load(), 1u);

                ScopedSystem movedB = std::move(sysB);
                ExpectFalse(sysB.IsRegistered());
                ExpectTrue(movedB.IsRegistered());
                ExpectTrue(movedB.SetEnabled(true));

                ExpectTrue(engine->Tick(0.25f).HasValue());
                ExpectEq(entities->Get<TagA>(eA)->id, 7u);
                ExpectEq(entities->Get<TagB>(eB)->id, 17u);
                ExpectEq(renderState.count.load(), 2u);
            }

            ExpectEq(scheduler->SystemCount(COM::System::Stage::Update), baseUpdateCount);
            ExpectEq(scheduler->SystemCount(COM::System::Stage::Render), baseRenderCount);
            ExpectFalse(scheduler->HasSystem(COM::System::Stage::Update, "Ergonomics::Move"));

            auto retained = engine.cast<COM::ISystemScheduler>();
            ExpectTrue(static_cast<bool>(retained));
            engine = {};
            ExpectEq(retained->SystemCount(COM::System::Stage::Update), 0u);
            ExpectFalse(retained->HasSystem(COM::System::Stage::Update, "TransformSystem"));
            ExpectFalse(retained->UnregisterSystem(1));
            return {};
        }

        std::expected<void, ZHLN::Test::TestFailure> part_b_deferred_command_buffer_and_busy_guards() {
            using namespace ZHLN;
            using namespace ZHLN::TestPluginErgonomics;
            using Test::ExpectEq;
            using Test::ExpectFalse;
            using Test::ExpectTrue;

            auto created = Test::Scene::CreateHeadlessEngine("COM Commands");
            if (!ExpectTrue(created.has_value()))
                return {};
            auto                   engine    = std::move(*created);
            COM::ISystemScheduler* scheduler = engine->Scheduler();
            COM::IEntities*        entities  = engine->Entities();
            COM::IFramePipeline*   pipeline  = engine->Borrow<COM::IFramePipeline>();
            auto                   lifecycle = engine.cast<COM::IEntityLifecycle>();
            if (!ExpectTrue(scheduler != nullptr && entities != nullptr && pipeline != nullptr && static_cast<bool>(lifecycle)))
                return {};

            Entity existing = entities->CreateEntity();
            (void)entities->Attach(existing, Velocity {.vx = 1.0f, .vy = 2.0f, .vz = 3.0f});
            Entity doomed = entities->CreateEntity();
            (void)entities->Attach(doomed, TagA {.id = 99});

            std::vector<Entity> cleanedUp;
            const auto          cbTok = lifecycle->AddCleanupCallback(
                +[](void* ud, COM::Span<const Entity> batch, bool) noexcept {
                    auto* out = static_cast<std::vector<Entity>*>(ud);
                    for (size_t i = 0; i < batch.size; ++i) {
                        out->push_back(batch.data[i]);
                    }
                },
                &cleanedUp
            );
            ExpectTrue(cbTok.HasValue());

            CommandTestState cmdState {
                .existingTarget  = existing,
                .despawnTarget   = doomed,
                .spawnBurstCount = 5,
                .emitBigBurst    = true,
            };
            ScopedSystem cmdSys;
            ExpectTrue(cmdSys.Register(scheduler, COM::System::Spec {
                .name              = "Ergonomics::Cmds",
                .run               = &CommandSystem,
                .userdata          = &cmdState,
                .usesCommandBuffer = true,
            }).HasValue());

            BusyAttemptState busyState {.scheduler = scheduler};
            ScopedSystem     busySys;
            ExpectTrue(busySys.Register(scheduler, COM::System::Spec {
                .name     = "Ergonomics::BusyGuard",
                .run      = &MidGraphGuardSystem,
                .userdata = &busyState,
            }).HasValue());
            busyState.selfToken = busySys.Token();

            ExpectTrue(pipeline->AdvanceFrame(1.0f / 60.0f).HasValue());
            ExpectTrue(pipeline->FinishFrame().HasValue());

            ExpectTrue(cmdState.executed);
            ExpectTrue(busyState.addRejectedBusy);
            ExpectTrue(busyState.removeRejectedBusy);
            ExpectTrue(busyState.swapWasBlocked);

            const auto* hp = entities->Get<Health>(existing);
            ExpectTrue(hp != nullptr && hp->current == 42 && hp->max == 50);
            ExpectTrue(entities->Get<Velocity>(existing) == nullptr);
            ExpectFalse(entities->IsAlive(doomed));
            ExpectEq(cleanedUp.size(), size_t {1});
            if (cleanedUp.size() == 1) {
                ExpectTrue(cleanedUp[0] == doomed);
            }

            auto qPos = COM::Query<const Position&, const TagA&>::From(*entities);
            ExpectTrue(qPos.HasValue() && qPos.Value().Count() == 5);
            auto qBlob = COM::Query<const BigBlob&>::From(*entities);
            ExpectTrue(qBlob.HasValue() && qBlob.Value().Count() == 80);

            ExpectTrue(cmdState.leakedPtr != nullptr);
            if (cmdState.leakedPtr != nullptr) {
                ExpectFalse(cmdState.leakedPtr->CreateEntity().IsValid());
                const auto lateAttach = cmdState.leakedPtr->Attach<TagA>(existing, TagA {.id = 1});
                ExpectFalse(lateAttach.HasValue());
            }

            lifecycle->RemoveCleanupCallback(cbTok.Value());
            return {};
        }

        std::expected<void, ZHLN::Test::TestFailure> part_c_double_buffered_thread_safe_event_bus() {
            using namespace ZHLN;
            using namespace ZHLN::TestPluginErgonomics;
            using Test::ExpectEq;
            using Test::ExpectTrue;

            auto created = Test::Scene::CreateHeadlessEngine("COM EventBus");
            if (!ExpectTrue(created.has_value()))
                return {};
            auto                   engine    = std::move(*created);
            COM::IEventBus*        events    = engine->Events();
            COM::ISystemScheduler* scheduler = engine->Scheduler();
            COM::IEntities*        entities  = engine->Entities();
            if (!ExpectTrue(events != nullptr && scheduler != nullptr && entities != nullptr))
                return {};

            Entity hero = entities->CreateEntity();
            (void)entities->Attach(hero, Position {.x = 0.0f, .y = 0.0f, .z = 0.0f});
            (void)entities->Attach(hero, Health {.current = 100, .max = 100});

            static constexpr auto kCompAccess = COM::Query<const Position&, Health&>::Accesses();
            static constexpr std::array kEvAccess {
                COM::System::ReadEvent<DamageEvent>(),
                COM::System::WriteEvent<SimdEvent>(),
            };

            MemberPlugin plugin {};
            ScopedSystem memberSys;
            ExpectTrue(memberSys.Register(scheduler, COM::System::Spec {
                .name          = "Ergonomics::MemberTick",
                .accesses      = COM::Span<const COM::System::ComponentAccess>(kCompAccess.data(), kCompAccess.size()),
                .eventAccesses = COM::Span<const COM::System::EventAccess>(kEvAccess.data(), kEvAccess.size()),
                .run           = &MemberPlugin::Run,
                .userdata      = &plugin,
            }).HasValue());

            const DamageEvent batch[2] {{.target = hero, .amount = 15}, {.target = hero, .amount = 25}};
            ExpectTrue(events->PublishBatch(COM::Span<const DamageEvent>(batch, 2)).HasValue());
            const auto preSwap = events->Read<DamageEvent>();
            ExpectTrue(preSwap.HasValue() && preSwap.Value().size == 0);

            ExpectTrue(engine->Tick(0.016f).HasValue());
            ExpectEq(plugin.ticks, 1u);
            ExpectEq(plugin.hits, 2u);
            ExpectEq(entities->Get<Health>(hero)->current, 60);

            ExpectEq(events->Read<SimdEvent>().Value().size, size_t {0});

            ExpectTrue(engine->Tick(0.016f).HasValue());
            ExpectEq(plugin.hits, 2u);
            const auto simdRes = events->Read<SimdEvent>();
            if (ExpectTrue(simdRes.HasValue() && simdRes.Value().size == 2)) {
                const auto* ptr = simdRes.Value().data;
                ExpectEq(reinterpret_cast<std::uintptr_t>(ptr) % alignof(SimdEvent), std::uintptr_t {0});
                ExpectTrue(std::fabs(ptr[0].lane[0] - 15.0f) < 1e-4f);
                ExpectTrue(std::fabs(ptr[1].lane[0] - 25.0f) < 1e-4f);
            }

            const auto driftRead = events->ReadEvents(
                Reflect::CanonicalTypeName<DamageEvent>(), sizeof(DamageEvent), alignof(DamageEvent), Reflect::LayoutHash<DamageEvent>() ^ 0x55ULL
            );
            ExpectTrue(!driftRead.HasValue() && driftRead.Error() == COM::Error::LayoutMismatch);

            ExpectTrue(events->Publish(DamageEvent {.target = hero, .amount = 5}).HasValue());
            engine->ClearScene();
            ExpectEq(events->Read<SimdEvent>().Value().size, size_t {0});
            events->SwapBuffers();
            ExpectEq(events->Read<DamageEvent>().Value().size, size_t {0});

            constexpr int            kThreads   = 4;
            constexpr int            kPerThread = 500;
            std::vector<std::thread> workers;
            workers.reserve(kThreads);
            for (int t = 0; t < kThreads; ++t) {
                workers.emplace_back([events, t] {
                    for (int i = 0; i < kPerThread; ++i) {
                        (void)events->Publish(DamageEvent {.target = {}, .amount = t * 1000 + i});
                    }
                });
            }
            for (auto& w : workers) {
                w.join();
            }
            events->SwapBuffers();
            const auto allDamage = events->Read<DamageEvent>();
            ExpectTrue(allDamage.HasValue());
            if (allDamage.HasValue()) {
                ExpectEq(allDamage.Value().size, static_cast<size_t>(kThreads * kPerThread));
            }

            const GamepadConnectionEvent padEv {.connected = true};
            ExpectTrue(events->Publish(padEv).HasValue());
            ExpectTrue(engine->Tick(0.016f).HasValue());
            const auto padRead = events->Read<GamepadConnectionEvent>();
            ExpectTrue(padRead.HasValue() && padRead.Value().size == 1 && padRead.Value().data[0].connected);

            auto retainedBus = engine.cast<COM::IEventBus>();
            ExpectTrue(static_cast<bool>(retainedBus));
            memberSys.Reset();
            engine = {};
            const auto postDestroyPub = retainedBus->Publish(DamageEvent {.target = {}, .amount = 1});
            ExpectTrue(!postDestroyPub.HasValue() && postDestroyPub.Error() == COM::Error::InvalidArgument);
            const auto postDestroyRead = retainedBus->Read<DamageEvent>();
            ExpectTrue(!postDestroyRead.HasValue() && postDestroyRead.Error() == COM::Error::InvalidArgument);
            retainedBus->SwapBuffers();
            retainedBus->ClearEvents();
            return {};
        }

        std::expected<void, ZHLN::Test::TestFailure> part_d_decoupled_importer_simulation_seam() {
            using namespace ZHLN;
            using namespace ZHLN::TestPluginErgonomics;
            using Test::ExpectEq;
            using Test::ExpectTrue;

            auto created = Test::Scene::CreateHostEngine("COM Importer Seam");
            if (!ExpectTrue(created.has_value()))
                return {};
            auto  engine = std::move(created->engine);
            auto& host   = *created->assets;

            auto importer = COM::Ref<SimulationSeamImporter>::Adopt(new SimulationSeamImporter());
            ExpectTrue(host.Register(importer.Get()).HasValue());

            Test::GraphicsRollbackProbe proxy(*engine->Graphics());
            ExpectTrue(proxy.Device().QueryInterface(COM::InterfaceIdOf<COM::ISimulation>()) == nullptr);

            auto lib = engine->Services()->Query<COM::IAssetLibrary>();
            const std::byte sampleByte[4] {std::byte {1}, std::byte {2}, std::byte {3}, std::byte {4}};

            if (lib) {
                const auto ok = host.LoadFromBytes(
                    lib.Get(), &proxy.Device(), engine->Simulation(), COM::Span<const std::byte>(sampleByte, 4), "probe/box.seamtest", nullptr
                );
                ExpectTrue(ok.HasValue() && ok.Value() == 0x5EA11ULL);
                ExpectTrue(importer->lastSimulation == engine->Simulation());
                const auto noSim = host.LoadFromBytes(
                    lib.Get(), &proxy.Device(), nullptr, COM::Span<const std::byte>(sampleByte, 4), "probe/box.seamtest", nullptr
                );
                ExpectTrue(!noSim.HasValue() && noSim.Error() == COM::AssetImportError::InvalidArgument);
            } else {
                const auto direct = importer->LoadFromBytes(
                    host.Files(), nullptr, &proxy.Device(), engine->Simulation(), COM::Span<const std::byte>(sampleByte, 4), "probe/box.seamtest", nullptr
                );
                ExpectTrue(direct.HasValue() && direct.Value() == 0x5EA11ULL);
                ExpectTrue(importer->lastSimulation == engine->Simulation());
                const auto noSim = importer->LoadFromBytes(
                    host.Files(), nullptr, &proxy.Device(), nullptr, COM::Span<const std::byte>(sampleByte, 4), "probe/box.seamtest", nullptr
                );
                ExpectTrue(!noSim.HasValue() && noSim.Error() == COM::AssetImportError::InvalidArgument);
            }
            ExpectTrue(host.Unregister(importer.Get()));
            return {};
        }
    };
};

} // namespace
