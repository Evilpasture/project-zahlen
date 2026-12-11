// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "TestsFramework.hpp"
#include "helpers/TestScene.hpp"

#include <Zahlen/ECS/Query.hpp>
#include <Zahlen/ECS/ScopedSystem.hpp>
#include <Zahlen/ECS/Systems.hpp>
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
#include <Zahlen/Engine/FrameTypes.hpp>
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

struct PrePhysicsState {
    uint32_t calls = 0;
    bool     contextComplete = false;
};

void InspectPrePhysicsContext(const System::RunContext* ctx, void* userdata) noexcept {
    auto* state = static_cast<PrePhysicsState*>(userdata);
    ++state->calls;
    state->contextComplete = ctx->actions != nullptr && ctx->audio != nullptr && ctx->logger != nullptr &&
                             ctx->services != nullptr && ctx->events != nullptr;
}

void IntegrateVelocity(const System::RunContext* ctx, void*) noexcept {
    const float dt = ctx->dt;
    if (const auto q = Query<const Velocity&, Components::TransformComponent&>::FromSliceSpan(ctx->slices); q.HasValue()) {
        q.Value().Each(
            [dt](const Velocity& v, Components::TransformComponent& t) noexcept {
                t.position.x += v.vx * dt;
                t.position.y += v.vy * dt;
                t.position.z += v.vz * dt;
            }
        );
    }
}

void RecordBeforeTransform(const System::RunContext* ctx, void* userdata) noexcept {
    auto* log = static_cast<OrderLog*>(userdata);
    log->entries.emplace_back("before_transform");
    log->lastDt         = ctx->dt;
    log->lastFrameIndex = ctx->frameIndex;
}

void RecordAfterTransform(const System::RunContext* ctx, void* userdata) noexcept {
    auto* log = static_cast<OrderLog*>(userdata);
    const auto q = Query<const Components::WorldTransformComponent&>::FromSliceSpan(ctx->slices);
    log->entries.emplace_back("after_transform:" + std::to_string(q.HasValue() ? q.Value().Count() : 0u));
}

void IncrementTagA(Query<TagA&> tags, Local<uint32_t> calls, FrameDt dt) {
    (void)dt;
    const uint32_t increment = ++*calls;
    tags.Each([increment](TagA& tag) noexcept { tag.id += increment; });
}

void IndependentTagB(const System::RunContext* ctx, void*) noexcept {
    if (const auto q = Query<TagB&>::FromSliceSpan(ctx->slices); q.HasValue()) {
        q.Value().Each([](TagB& b) noexcept { b.id += 10; });
    }
}

struct MemberPlugin {
    uint32_t ticks      = 0;
    uint32_t hits       = 0;
    uint32_t resetCalls = 0;

    static void Reset(void* userdata) noexcept {
        auto* self = static_cast<MemberPlugin*>(userdata);
        self->ticks = 0;
        self->hits = 0;
        ++self->resetCalls;
    }

    void Tick(const System::RunContext& ctx) noexcept {
        ++ticks;
        const auto q = Query<const Position&, Health&>::FromSliceSpan(ctx.slices);
        if (!q.HasValue()) {
            return;
        }
        IEventBus* events = ctx.events;
        const auto reader = events->Read<DamageEvent>();
        if (!reader.HasValue()) {
            return;
        }
        const auto span = reader.Value();
        for (size_t i = 0; i < span.size; ++i) {
            const DamageEvent& ev = span.data[i];
            (void)q.Value().Visit(ev.target, [&](const Position&, Health& h) noexcept {
                h.current -= ev.amount;
                ++hits;
            });
            SimdEvent out {};
            out.lane[0] = static_cast<float>(ev.amount);
            out.lane[7] = static_cast<float>(ticks);
            (void)events->Publish(out);
        }
    }

    static void Run(const System::RunContext* ctx, void* userdata) noexcept {
        static_cast<MemberPlugin*>(userdata)->Tick(*ctx);
    }
};

// Shared public vocabulary & unified CallableInspector checks.
static_assert(std::is_same_v<ZHLN::ECS::ComponentSlice, ZHLN::ComponentSlice>);
static_assert(ZHLN::Reflect::CallableInspector<&MemberPlugin::Tick>::isMemberFunction);
static_assert(!ZHLN::Reflect::CallableInspector<&MemberPlugin::Tick>::isConstMember);
static_assert(std::is_same_v<ZHLN::Reflect::CallableInspector<&MemberPlugin::Tick>::ObjectType, MemberPlugin>);
static_assert(ZHLN::Reflect::CallableInspector<&MemberPlugin::Tick>::ParameterCount() == 1);
static_assert(ZHLN::Reflect::CallableInspector<&MemberPlugin::Tick>::Name() == "MemberPlugin");

struct CommandTestState {
    Entity               existingTarget {};
    Entity               despawnTarget {};
    ICommandBuffer* leakedPtr       = nullptr;
    uint32_t             spawnBurstCount = 0;
    bool                 emitBigBurst    = false;
    bool                 executed        = false;
};

void CommandSystem(const System::RunContext* ctx, void* userdata) noexcept {
    auto*                        state = static_cast<CommandTestState*>(userdata);
    ICommandBuffer* cmds = ctx->commands;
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
    ISystemScheduler* scheduler          = nullptr;
    uint64_t               selfToken          = 0;
    bool                   addRejectedBusy    = false;
    bool                   removeRejectedBusy = false;
    bool                   swapWasBlocked     = false;
};

void DummyNoop(const System::RunContext*, void*) noexcept {}

void MidGraphGuardSystem(const System::RunContext* ctx, void* userdata) noexcept {
    auto* state = static_cast<BusyAttemptState*>(userdata);
    if (state->scheduler != nullptr) {
        const auto add = state->scheduler->RegisterSystem(System::Spec {
            .name = "Ergonomics::LateSystem",
            .run  = &DummyNoop,
        });
        state->addRejectedBusy    = (!add.HasValue() && add.Error() == System::Error::SchedulerBusy);
        state->removeRejectedBusy = !state->scheduler->UnregisterSystem(state->selfToken);
    }
    if (ctx->events != nullptr) {
        IEventBus* bus = ctx->events;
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

void RenderStageSystem(const System::RunContext*, void* userdata) noexcept {
    static_cast<RenderCounterState*>(userdata)->count.fetch_add(1, std::memory_order::relaxed);
}

class SimulationSeamImporter final : public COM::Implements<SimulationSeamImporter, IAssetImporter> {
  public:
    ISimulation* lastSimulation = nullptr;
    uint32_t          calls          = 0;

    auto FormatName() const noexcept -> COM::StringView override {
        return COM::StringView("seamtest");
    }

    auto LoadFromBytes(
        IAssetFileProvider*,
        IAssetLibrary*,
        IGraphicsDevice* graphics,
        ISimulation*     simulation,
        COM::Span<const std::byte>,
        COM::StringView,
        const COM::ChainInNode*
    ) noexcept -> COM::Result<uint64_t, AssetImportError> override {
        if (graphics == nullptr) {
            return AssetImportError::InvalidArgument;
        }
        ++calls;
        lastSimulation = simulation;
        if (simulation == nullptr) {
            return AssetImportError::InvalidArgument;
        }
        const FVec3    verts[3] {{0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}};
        const uint32_t idx[3] {0, 1, 2};
        const auto     shape = simulation->CreateTriangleMeshShape(COM::Span<const FVec3>(verts, 3), COM::Span<const uint32_t>(idx, 3));
        if (!shape.HasValue()) {
            return AssetImportError::InvalidArgument;
        }
        simulation->DestroyTriangleMeshShape(shape.Value());
        return uint64_t {0x5EA11ULL};
    }

    auto LoadFromVirtualPath(
        IAssetFileProvider*,
        IAssetLibrary*,
        IGraphicsDevice* graphics,
        ISimulation*     simulation,
        COM::StringView,
        const COM::ChainInNode*
    ) noexcept -> COM::Result<uint64_t, AssetImportError> override {
        if (graphics == nullptr) {
            return AssetImportError::InvalidArgument;
        }
        ++calls;
        lastSimulation = simulation;
        return uint64_t {0x5EA12ULL};
    }

    void UnloadTextures(IGraphicsDevice*) noexcept override {}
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
            IEntities* entities = engine->Entities();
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
                entities->Attach(e, Position {.x = static_cast<float>(i), .y = 0.0f, .z = 0.0f});
                posOnly.push_back(e);
            }
            Entity both[3] {};
            for (int i = 0; i < 3; ++i) {
                both[i] = posOnly[static_cast<size_t>(i * 4 + 1)];
                entities->Attach(both[i], Velocity {.vx = 2.0f, .vy = 3.0f, .vz = 0.0f});
                entities->Attach(both[i], Health {.current = 50 + i * 10, .max = 100});
            }
            Entity velOnly = entities->CreateEntity();
            entities->Attach(velOnly, Velocity {.vx = 9.0f, .vy = 9.0f, .vz = 9.0f});

            // 1-component fast path.
            auto q1 = Query<const Position&>::From(*entities);
            if (!ExpectTrue(q1.HasValue()))
                return {};
            ExpectEq(q1.Value().Count(), size_t {16});

            // 3-component mutation over raw contiguous buffers.
            auto q3 = Query<Position&, const Velocity&, const Health&>::From(*entities);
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

            // Optional pointers do not narrow the required Position pool; the
            // exclusion is read-only and removes only entities carrying TagB.
            entities->Attach(posOnly[0], TagB {.id = 7});
            auto optionalFiltered = Query<Position&, const Health*, Without<TagB>>::From(*entities);
            if (!ExpectTrue(optionalFiltered.HasValue()))
                return {};
            ExpectEq(optionalFiltered.Value().Count(), size_t {15});
            ExpectTrue(optionalFiltered.Value().Contains(both[1]));
            ExpectFalse(optionalFiltered.Value().Contains(posOnly[0]));
            uint32_t withHealth = 0;
            uint32_t withoutHealth = 0;
            optionalFiltered.Value().Each([&](Position&, const Health* health) noexcept {
                if (health != nullptr) {
                    ++withHealth;
                } else {
                    ++withoutHealth;
                }
            });
            // All three `both` entities retain Health; only posOnly[0] carries TagB.
            ExpectEq(withHealth, 3u);
            ExpectEq(withoutHealth, 12u);
            auto writableOptional = Query<const Position&, Health*>::From(*entities);
            if (!ExpectTrue(writableOptional.HasValue()))
                return {};
            uint32_t mutatedOptional = 0;
            writableOptional.Value().Each([&](const Position&, Health* health) noexcept {
                if (health != nullptr) {
                    ++health->current;
                    ++mutatedOptional;
                }
            });
            ExpectEq(mutatedOptional, 3u);
            constexpr auto optionalAccesses = Query<Position&, const Health*, Without<TagB>>::Accesses();
            ExpectTrue(optionalAccesses[0].writable);
            ExpectFalse(optionalAccesses[1].writable);
            ExpectFalse(optionalAccesses[2].writable);
            constexpr auto writableOptionalAccesses = Query<const Position&, Health*>::Accesses();
            ExpectFalse(writableOptionalAccesses[0].writable);
            ExpectTrue(writableOptionalAccesses[1].writable);
            uint32_t optionalVisit = 0;
            ExpectTrue(optionalFiltered.Value().Visit(both[1], [&](Position&, const Health* health) noexcept {
                optionalVisit = health != nullptr ? static_cast<uint32_t>(health->current) : 0u;
            }));
            ExpectEq(optionalVisit, 61u);

            auto absentOptional = Query<const Position&, const BigBlob*>::From(*entities);
            if (!ExpectTrue(absentOptional.HasValue()))
                return {};
            uint32_t absentCount = 0;
            absentOptional.Value().Each([&](const Position&, const BigBlob* blob) noexcept {
                if (blob == nullptr) {
                    ++absentCount;
                }
            });
            ExpectEq(absentOptional.Value().Count(), size_t {16});
            ExpectEq(absentCount, 16u);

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
            auto logic = CreateLogicWorld();
            if (ExpectTrue(logic.has_value())) {
                IEntities* le = (*logic)->Entities();
                Entity                  e = le->CreateEntity();
                le->Attach(e, Position {.x = 7.0f, .y = 8.0f, .z = 9.0f});
                auto lq = Query<const Position&>::From(*le);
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
            ISystemScheduler* scheduler = engine->Scheduler();
            IEntities*        entities  = engine->Entities();
            IFramePipeline*   pipeline  = engine->Borrow<IFramePipeline>();
            if (!ExpectTrue(scheduler != nullptr && entities != nullptr && pipeline != nullptr))
                return {};

            // Core TransformSystem anchor is discoverable.
            ExpectTrue(scheduler->HasSystem(System::Stage::Update, "TransformSystem"));
            const uint32_t basePrePhysicsCount = scheduler->SystemCount(System::Stage::PrePhysics);
            const uint32_t baseUpdateCount     = scheduler->SystemCount(System::Stage::Update);
            const uint32_t baseRenderCount     = scheduler->SystemCount(System::Stage::Render);

            Entity mover = entities->CreateEntity();
            entities->Attach(mover, Components::TransformComponent {.position = {1.0f, 2.0f, 3.0f}});
            entities->Attach(mover, Components::WorldTransformComponent {});
            entities->Attach(mover, Velocity {.vx = 10.0f, .vy = 0.0f, .vz = -4.0f});

            Entity eA = entities->CreateEntity();
            entities->Attach(eA, TagA {.id = 5});
            Entity eB = entities->CreateEntity();
            entities->Attach(eB, TagB {.id = 7});

            OrderLog           orderLog {};
            RenderCounterState renderState {};
            PrePhysicsState    prePhysicsState {};

            static constexpr auto kMoveAccess  = Query<const Velocity&, Components::TransformComponent&>::Accesses();
            static constexpr auto kWorldAccess = Query<const Components::WorldTransformComponent&>::Accesses();
            static constexpr std::array kTagBAccess {System::Write<TagB>()};

            {
                ScopedSystem sysPrePhysics;
                ScopedSystem sysMove;
                ScopedSystem sysBefore;
                ScopedSystem sysAfter;
                ScopedSystem sysA;
                ScopedSystem sysB;
                ScopedSystem sysRender;

                ExpectTrue(sysPrePhysics.Register(*scheduler, System::Spec {
                    .name     = "Ergonomics::PrePhysics",
                    .stage    = System::Stage::PrePhysics,
                    .run      = &InspectPrePhysicsContext,
                    .userdata = &prePhysicsState,
                }).HasValue());
                ExpectTrue(sysMove.Register(*scheduler, System::Spec {
                    .name      = "Ergonomics::Move",
                    .placement = System::Placement::Before,
                    .anchor    = "TransformSystem",
                    .accesses  = COM::Span<const System::ComponentAccess>(kMoveAccess.data(), kMoveAccess.size()),
                    .run       = &IntegrateVelocity,
                }).HasValue());
                ExpectTrue(sysBefore.Register(*scheduler, System::Spec {
                    .name      = "Ergonomics::Before",
                    .placement = System::Placement::Before,
                    .anchor    = "TransformSystem",
                    .run       = &RecordBeforeTransform,
                    .userdata  = &orderLog,
                }).HasValue());
                ExpectTrue(sysAfter.Register(*scheduler, System::Spec {
                    .name      = "Ergonomics::After",
                    .placement = System::Placement::After,
                    .anchor    = "TransformSystem",
                    .accesses  = COM::Span<const System::ComponentAccess>(kWorldAccess.data(), kWorldAccess.size()),
                    .run       = &RecordAfterTransform,
                    .userdata  = &orderLog,
                }).HasValue());
                auto sysAResult = AddSystem<&IncrementTagA>(*scheduler, System::Stage::Update);
                ExpectTrue(sysAResult.has_value());
                if (sysAResult.has_value()) sysA = std::move(sysAResult.value());
                ExpectTrue(sysB.Register(*scheduler, System::Spec {
                    .name     = "Ergonomics::TagB",
                    .accesses = COM::Span<const System::ComponentAccess>(kTagBAccess.data(), kTagBAccess.size()),
                    .run      = &IndependentTagB,
                }).HasValue());
                ExpectTrue(sysRender.Register(*scheduler, System::Spec {
                    .name     = "Ergonomics::Render",
                    .stage    = System::Stage::Render,
                    .run      = &RenderStageSystem,
                    .userdata = &renderState,
                }).HasValue());

                ExpectEq(scheduler->SystemCount(System::Stage::PrePhysics), basePrePhysicsCount + 1u);
                ExpectEq(scheduler->SystemCount(System::Stage::Update), baseUpdateCount + 5u);
                ExpectEq(scheduler->SystemCount(System::Stage::Render), baseRenderCount + 1u);

                // Validation errors.
                const auto dup = scheduler->RegisterSystem(System::Spec {.name = "Ergonomics::Move", .run = &DummyNoop});
                ExpectTrue(!dup.HasValue() && dup.Error() == System::Error::DuplicateName);

                const auto missingAnchor = scheduler->RegisterSystem(System::Spec {
                    .name      = "Ergonomics::Orphan",
                    .placement = System::Placement::Before,
                    .anchor    = "NoSuchSystem",
                    .run       = &DummyNoop,
                });
                ExpectTrue(!missingAnchor.HasValue() && missingAnchor.Error() == System::Error::AnchorNotFound);

                // Drifted layout hash fails at registration.
                System::ComponentAccess badAcc = System::Read<Velocity>();
                badAcc.layoutHash ^= 0x1ULL;
                const auto badDescRes = scheduler->RegisterSystem(System::Spec {
                    .name     = "Ergonomics::BadHash",
                    .accesses = COM::Span<const System::ComponentAccess>(&badAcc, 1),
                    .run      = &DummyNoop,
                });
                ExpectTrue(!badDescRes.HasValue() && badDescRes.Error() == System::Error::ComponentLayoutMismatch);

                // Writable read-only published component rejected.
                const System::ComponentAccess roAcc = System::Write<Components::AudioSourceComponent>();
                const auto roRes = scheduler->RegisterSystem(System::Spec {
                    .name     = "Ergonomics::WriteAudioSource",
                    .accesses = COM::Span<const System::ComponentAccess>(&roAcc, 1),
                    .run      = &DummyNoop,
                });
                ExpectTrue(!roRes.HasValue() && roRes.Error() == System::Error::ComponentNotAccessible);

                // Conflicting Read + Write same component rejected.
                const System::ComponentAccess dupAcc[2] {System::Read<TagA>(), System::Write<TagA>()};
                const auto conflictRes = scheduler->RegisterSystem(System::Spec {
                    .name     = "Ergonomics::Conflict",
                    .accesses = COM::Span<const System::ComponentAccess>(dupAcc, 2),
                    .run      = &DummyNoop,
                });
                ExpectTrue(!conflictRes.HasValue() && conflictRes.Error() == System::Error::ConflictingAccess);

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
                ExpectFalse(sysB.Active());
                ExpectTrue(movedB.Active());
                ExpectTrue(static_cast<bool>(movedB));
                // Verify adopting (ISystemScheduler*, uint64_t) ctor mirrors ScopedService.
                const uint64_t releasedToken = movedB.Release();
                ExpectFalse(movedB.Active());
                movedB = ScopedSystem(scheduler, releasedToken);
                ExpectTrue(movedB.Active());
                ExpectEq(movedB.Token(), releasedToken);
                ExpectTrue(movedB.SetEnabled(true));

                // Verify Query::FromSliceSpan returns COM::Error on null / OOB / overflow.
                static_assert(std::is_final_v<ScopedSystem>);
                const auto nullSpan = Query<const Position&>::FromSliceSpan(COM::Span<const ComponentSlice> {});
                ExpectFalse(nullSpan.HasValue());
                ExpectEq(nullSpan.Error(), COM::Error::NullArgument);
                const ComponentSlice oneSlice {};
                const COM::Span<const ComponentSlice> span1(&oneSlice, 1);
                const auto tooShort = Query<const Position&, Health&>::FromSliceSpan(span1);
                ExpectFalse(tooShort.HasValue());
                ExpectEq(tooShort.Error(), COM::Error::InvalidArgument);
                const auto overflowOffset = Query<const Position&>::FromSliceSpan(span1, static_cast<size_t>(-1));
                ExpectFalse(overflowOffset.HasValue());
                ExpectEq(overflowOffset.Error(), COM::Error::InvalidArgument);

                // This second engine tick advances PrePhysics one additional time.
                ExpectTrue(engine->Tick(0.25f).HasValue());
                ExpectEq(prePhysicsState.calls, 2u);
                ExpectTrue(prePhysicsState.contextComplete);
                ExpectEq(entities->Get<TagA>(eA)->id, 8u);
                ExpectEq(entities->Get<TagB>(eB)->id, 17u);
                ExpectEq(renderState.count.load(), 2u);
            }

            ExpectEq(scheduler->SystemCount(System::Stage::PrePhysics), basePrePhysicsCount);
            ExpectEq(scheduler->SystemCount(System::Stage::Update), baseUpdateCount);
            ExpectEq(scheduler->SystemCount(System::Stage::Render), baseRenderCount);
            ExpectFalse(scheduler->HasSystem(System::Stage::Update, "Ergonomics::Move"));

            auto retained = engine.cast<ISystemScheduler>();
            ExpectTrue(static_cast<bool>(retained));
            engine = {};
            ExpectEq(retained->SystemCount(System::Stage::Update), 0u);
            ExpectFalse(retained->HasSystem(System::Stage::Update, "TransformSystem"));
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
            ISystemScheduler* scheduler = engine->Scheduler();
            IEntities*        entities  = engine->Entities();
            IFramePipeline*   pipeline  = engine->Borrow<IFramePipeline>();
            auto                   lifecycle = engine.cast<IEntityLifecycle>();
            if (!ExpectTrue(scheduler != nullptr && entities != nullptr && pipeline != nullptr && static_cast<bool>(lifecycle)))
                return {};

            Entity existing = entities->CreateEntity();
            entities->Attach(existing, Velocity {.vx = 1.0f, .vy = 2.0f, .vz = 3.0f});
            Entity doomed = entities->CreateEntity();
            entities->Attach(doomed, TagA {.id = 99});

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
            ExpectTrue(cmdSys.Register(*scheduler, System::Spec {
                .name              = "Ergonomics::Cmds",
                .run               = &CommandSystem,
                .userdata          = &cmdState,
                .usesCommandBuffer = true,
            }).HasValue());

            BusyAttemptState busyState {.scheduler = scheduler};
            ScopedSystem     busySys;
            ExpectTrue(busySys.Register(*scheduler, System::Spec {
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

            auto qPos = Query<const Position&, const TagA&>::From(*entities);
            ExpectTrue(qPos.HasValue() && qPos.Value().Count() == 5);
            auto qBlob = Query<const BigBlob&>::From(*entities);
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
            IEventBus*        events    = engine->Events();
            ISystemScheduler* scheduler = engine->Scheduler();
            IEntities*        entities  = engine->Entities();
            if (!ExpectTrue(events != nullptr && scheduler != nullptr && entities != nullptr))
                return {};

            Entity hero = entities->CreateEntity();
            entities->Attach(hero, Position {.x = 0.0f, .y = 0.0f, .z = 0.0f});
            entities->Attach(hero, Health {.current = 100, .max = 100});

            static constexpr auto kCompAccess = Query<const Position&, Health&>::Accesses();
            static constexpr std::array kEvAccess {
                System::ReadEvent<DamageEvent>(),
                System::WriteEvent<SimdEvent>(),
            };

            MemberPlugin plugin {};
            ScopedSystem memberSys;
            ExpectTrue(memberSys.Register(*scheduler, System::Spec {
                .name          = "Ergonomics::MemberTick",
                .accesses      = COM::Span<const System::ComponentAccess>(kCompAccess.data(), kCompAccess.size()),
                .eventAccesses = COM::Span<const System::EventAccess>(kEvAccess.data(), kEvAccess.size()),
                .run           = &MemberPlugin::Run,
                .userdata      = &plugin,
                .reset         = &MemberPlugin::Reset,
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
            ExpectEq(plugin.resetCalls, 1u);
            ExpectEq(plugin.ticks, 0u);
            ExpectEq(plugin.hits, 0u);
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

            auto retainedBus = engine.cast<IEventBus>();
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
            ExpectTrue(proxy.Device().QueryInterface(COM::InterfaceIdOf<ISimulation>()) == nullptr);

            auto lib = engine->Services()->Query<IAssetLibrary>();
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
                ExpectTrue(!noSim.HasValue() && noSim.Error() == AssetImportError::InvalidArgument);
            } else {
                const auto direct = importer->LoadFromBytes(
                    host.Files(), nullptr, &proxy.Device(), engine->Simulation(), COM::Span<const std::byte>(sampleByte, 4), "probe/box.seamtest", nullptr
                );
                ExpectTrue(direct.HasValue() && direct.Value() == 0x5EA11ULL);
                ExpectTrue(importer->lastSimulation == engine->Simulation());
                const auto noSim = importer->LoadFromBytes(
                    host.Files(), nullptr, &proxy.Device(), nullptr, COM::Span<const std::byte>(sampleByte, 4), "probe/box.seamtest", nullptr
                );
                ExpectTrue(!noSim.HasValue() && noSim.Error() == AssetImportError::InvalidArgument);
            }
            ExpectTrue(host.Unregister(importer.Get()));
            return {};
        }
    };
};

} // namespace
