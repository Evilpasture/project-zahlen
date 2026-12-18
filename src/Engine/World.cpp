// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ArticulationContext.hpp"
#include "Errors.hpp"
#include "Globals.hpp"
#include "Hierarchy.hpp"
#include "System/CharacterMotor.hpp"
#include "System/Physics.hpp"
#include "System/SceneCleanup.hpp"
#include "System/Transform.hpp"
#include "SystemWiring.hpp"
#include <Core/Arena.hpp>
#include <Core/ErrorCode.hpp>
#include <ECS/ECS.hpp>
#include <ECS/EntityCommandBuffer.hpp>
#include <ECS/EventBus.hpp>
#include <ECS/ExtensionServices.hpp>
#include <ECS/SystemGraph.hpp>
#include <Engine/Frame.hpp>
#include <Engine/PoseUploads.hpp>
#include <Engine/Services.hpp>
#include <Engine/World.hpp>
#include <Physics/Physics.hpp>
#include <Threading/Thread.hpp>
#include <Zahlen/Core/Defer.hpp>
#include <Zahlen/Core/Profiler.hpp>
#include <Zahlen/Engine/Clock.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/Threading/TaskSystem.hpp>
#include <cstddef>
#include <memory>
#include <new>
#include <utility>
#include <vector>

namespace ZHLN {
namespace {
// Per-worker scratch. A system's SoAScratch allocation is capped by this, so it
// is the number to raise when a system reports that its scratch does not fit --
// one arena per worker, so the process total is this times the worker count.
constexpr size_t kWorkerScratchBytes = 256 * 1024;
} // namespace

struct World::Impl {
    std::unique_ptr<PhysicsContext>           physicsContext;
    ECS::Registry                             registry;
    ECS::EventBus                             eventBus;
    std::unique_ptr<ECS::EntityCommandBuffer> mainECB;
    std::unique_ptr<ArticulationContext>      articulationContext;

    ECS::ExtensionServices                     extensions;
    std::vector<World::EntityCleanupListener>  entityCleanupListeners;
    Clock                                      frameClock;
    std::unique_ptr<WorkerScratchPool>         workerScratch;
    PoseUploadQueue                            poseUploads;
    std::unique_ptr<SimServices>               simServices;
    std::unique_ptr<SimGraph>                  prePhysicsGraph;
    std::unique_ptr<SimGraph>                  fixedStepGraph;
    std::unique_ptr<SimGraph>                  updateGraph;
    uint64_t                                   frameCounter = 0;

    bool joltAcquired = false;
};

auto World::Create(const PhysicsConfig& physicsConfig, const bool deferECBDestroy)
    -> std::expected<std::unique_ptr<World>, ErrorCode> {
    ZHLN::Fiber::InitMainThread();

    auto instance = std::unique_ptr<World>(new (std::nothrow) World());
    if (!instance) {
        return std::unexpected(WorldInitError::WorldAllocationFailed);
    }

    instance->_impl = std::make_unique<Impl>();
    auto& impl      = *instance->_impl;

    // One pass per domain struct: the registry reflects the nested types of a
    // class, and the vocabulary is four classes by domain.
    impl.registry.RegisterAllComponentsIn<PhysicsComponents>();
    impl.registry.RegisterAllComponentsIn<RenderComponents>();
    impl.registry.RegisterAllComponentsIn<AudioComponents>();
    impl.registry.RegisterAllComponentsIn<EngineComponents>();

    AcquireJoltRegistration();
    impl.joltAcquired = true;

    impl.physicsContext      = std::make_unique<PhysicsContext>(physicsConfig);
    impl.mainECB             = std::make_unique<ECS::EntityCommandBuffer>(impl.registry, deferECBDestroy ? &MarkPendingDestroy : nullptr);
    impl.articulationContext = std::make_unique<ArticulationContext>();

    impl.simServices = std::make_unique<SimServices>(SimServices {
        .physics      = *impl.physicsContext,
        .audio        = std::nullopt,
        .input        = std::nullopt,
        .articulation = *impl.articulationContext,
        .events       = impl.eventBus,
        .extensions   = impl.extensions,
        .poseUploads  = impl.poseUploads,
    });
    impl.prePhysicsGraph = std::make_unique<SimGraph>(impl.registry, *impl.simServices, &MarkPendingDestroy);
    impl.fixedStepGraph  = std::make_unique<SimGraph>(impl.registry, *impl.simServices, &MarkPendingDestroy);
    impl.updateGraph     = std::make_unique<SimGraph>(impl.registry, *impl.simServices, &MarkPendingDestroy);
    BuildSimulationGraphs(*instance, /*includeAudio=*/false);

    return instance;
}

World::~World() {
    if (_impl == nullptr) {
        return;
    }

    _impl->prePhysicsGraph.reset();
    _impl->fixedStepGraph.reset();
    _impl->updateGraph.reset();
    _impl->simServices.reset();
    _impl->workerScratch.reset();
    _impl->extensions.Clear();
    _impl->poseUploads.Clear();
    _impl->mainECB.reset();

    // A standalone World can still contain physics owners. Release the bulk
    // handles before clearing their components and tearing down Jolt.
    auto& registry = _impl->registry;
    if (_impl->physicsContext != nullptr) {
        if (!registry.GetEntitiesWith<Components::RagdollComponent>().empty()) {
            std::vector<Physics::RagdollID> ragdolls;
            for (auto& component: registry.GetRawArray<Components::RagdollComponent>()) {
                if (_impl->articulationContext != nullptr) {
                    _impl->articulationContext->RemoveJointState(component.ragdollID);
                }
                ragdolls.push_back(std::exchange(component.ragdollID, Physics::RagdollID {}));
                component.isAddedToPhysics = false;
            }
            _impl->physicsContext->DestroyRagdolls(ragdolls);
        }
        {
            std::vector<Physics::BodyID> bodies;
            for (auto& component: registry.GetRawArray<Components::StaticBodyComponent>()) {
                bodies.push_back(std::exchange(component.bodyID, Physics::StaticBodyID {}));
            }
            for (auto& component: registry.GetRawArray<Components::KinematicBodyComponent>()) {
                bodies.push_back(std::exchange(component.bodyID, Physics::KinematicBodyID {}));
            }
            for (auto& component: registry.GetRawArray<Components::DynamicBodyComponent>()) {
                bodies.push_back(std::exchange(component.bodyID, Physics::DynamicBodyID {}));
            }
            for (auto& component: registry.GetRawArray<Components::CharacterBodyComponent>()) {
                bodies.push_back(std::exchange(component.bodyID, Physics::CharacterID {}));
            }
            for (auto& component: registry.GetRawArray<Components::SensorComponent>()) {
                bodies.push_back(std::exchange(component.bodyID, Physics::BodyID {}));
            }
            if (!bodies.empty()) {
                _impl->physicsContext->DestroyBodies(bodies);
            }
        }
    }
    registry.Clear();
    _impl->articulationContext.reset();
    _impl->physicsContext.reset();

    if (_impl->joltAcquired) {
        ReleaseJoltRegistration();
    }
}

void World::BindHostServices(ZHLN::Optional<AudioContext&> audio, ZHLN::Optional<InputContext&> input) noexcept {
    _impl->simServices->audio = audio;
    _impl->simServices->input = input;
}

auto World::GetRegistry() -> ECS::Registry& {
    return _impl->registry;
}
auto World::GetRegistry() const -> const ECS::Registry& {
    return _impl->registry;
}
auto World::GetPhysics() -> PhysicsContext& {
    return *_impl->physicsContext;
}
auto World::GetPhysics() const -> const PhysicsContext& {
    return *_impl->physicsContext;
}
auto World::GetMainECB() -> ECS::EntityCommandBuffer& {
    return *_impl->mainECB;
}
auto World::GetEventBus() noexcept -> ECS::EventBus& {
    return _impl->eventBus;
}
auto World::GetEventBus() const noexcept -> const ECS::EventBus& {
    return _impl->eventBus;
}
auto World::GetArticulationContext() -> ArticulationContext& {
    return *_impl->articulationContext;
}
auto World::GetArticulationContext() const -> const ArticulationContext& {
    return *_impl->articulationContext;
}
auto World::PoseUploads() noexcept -> PoseUploadQueue& {
    return _impl->poseUploads;
}
void World::PushKinematicPose(uint32_t jointOffset, std::span<const Mat4x4> modelJoints) {
    _impl->poseUploads.PushKinematic(jointOffset, modelJoints);
}
auto World::Services() noexcept -> ECS::ExtensionServices& {
    return _impl->extensions;
}
auto World::Services() const noexcept -> const ECS::ExtensionServices& {
    return _impl->extensions;
}
auto World::GetPrePhysicsGraph() -> SimGraph& {
    return *_impl->prePhysicsGraph;
}
auto World::GetFixedStepGraph() -> SimGraph& {
    return *_impl->fixedStepGraph;
}
auto World::GetUpdateGraph() -> SimGraph& {
    return *_impl->updateGraph;
}

auto World::MakeFrame(float dt, FrameAlpha alpha) -> Frame {
    if (_impl->workerScratch == nullptr) {
        _impl->workerScratch = std::make_unique<WorkerScratchPool>(kWorkerScratchBytes, TaskSystem::GetWorkerCount());
    }
    return Frame {
        .frame   = FrameIndex {_impl->frameCounter},
        .alpha   = alpha,
        .dt      = FrameDt {dt},
        .scratch = _impl->workerScratch.get(),
    };
}

void World::ResetWorkerScratch() noexcept {
    if (_impl->workerScratch != nullptr) {
        _impl->workerScratch->ResetAll();
    }
}

auto World::GetClock() noexcept -> Clock& {
    return _impl->frameClock;
}
auto World::GetClock() const noexcept -> const Clock& {
    return _impl->frameClock;
}
auto World::ConsumeFixedSteps(const float dt) noexcept -> FixedStepBatch {
    _impl->frameClock.Advance(static_cast<double>(dt));
    return _impl->frameClock.ConsumeFixedSteps(kFixedStepDt, kMaxFixedSteps);
}
auto World::GetCurrentFrame() const noexcept -> uint64_t {
    return _impl->frameCounter;
}
void World::IncrementFrameCounter() noexcept {
    ++_impl->frameCounter;
}

void World::RunPrePhysics(const float dt, const FrameAlpha alpha) {
    ResetWorkerScratch();
    _impl->prePhysicsGraph->Execute(MakeFrame(dt, alpha));
}

void World::StepPhysics(const float dt, const uint32_t fixedSteps, const FrameAlpha alpha) {
    StepPhysics(dt, fixedSteps, alpha, SubstepHooks {});
}

void World::StepPhysics(const float dt, const uint32_t fixedSteps, const FrameAlpha alpha, const SubstepHooks& hooks) {
    ZHLN::ScopedTimer profTimer("ECS System: Physics & Movement");
    auto&             physics  = *_impl->physicsContext;
    auto&             registry = _impl->registry;
    physics.ClearContactEvents();
    for (uint32_t step = 0; step < fixedSteps; ++step) {
        if (hooks.preStep != nullptr) {
            hooks.preStep(hooks.userData, kFixedStepDt);
        }
        CharacterMotorSystem::PreStep(registry, physics, kFixedStepDt);
        // A private buffer is played here, not at simulation-graph or main
        // buffer playback: hooks in the next substep must see consumed commands.
        _impl->updateGraph->InvokeSequentialAndPlayback<&PhysicsSystem::CommitImpulses>(MakeFrame(dt, alpha));
        // COM FixedStep systems run here, once per substep at the fixed dt,
        // after impulse playback and before the Jolt step they feed.
        _impl->fixedStepGraph->Execute(MakeFrame(kFixedStepDt, alpha));
        physics.Step(kFixedStepDt);
        CharacterMotorSystem::PostStep(registry, physics);
        if (hooks.postStep != nullptr) {
            hooks.postStep(hooks.userData);
        }
    }
}

void World::RunUpdate(const float dt, const FrameAlpha alpha) {
    // Before Execute, and on this thread: the scratch arenas are per-worker and
    // this is the last point at which no worker holds a pointer into one.
    ResetWorkerScratch();
    _impl->updateGraph->Execute(MakeFrame(dt, alpha));
}

void World::PlaybackCommands() {
    _impl->mainECB->Playback();
}

void World::UpdateTransformHistory(const float dt, const FrameAlpha alpha) {
    ZHLN::ScopedTimer profTimer("ECS System: Update Transform History");
    _impl->updateGraph->InvokeSequential<&TransformSystem::UpdateTransformHistory>(MakeFrame(dt, alpha));
}

void World::Advance(const float dt) {
    auto& bus = _impl->eventBus;
    bus.SwapBuffersForFrame();
    bus.SetSwapBlocked(true);
    ZHLN::defer unlockSwap([&]() noexcept { bus.SetSwapBlocked(false); });

    const FixedStepBatch batch = ConsumeFixedSteps(dt);
    const FrameAlpha     alpha {batch.alpha};

    RunPrePhysics(dt, alpha);
    StepPhysics(dt, batch.steps, alpha);
    RunUpdate(dt, alpha);
    PlaybackCommands();
    ProcessPendingDestroy();
    UpdateTransformHistory(dt, alpha);
    _impl->poseUploads.Clear();
    ++_impl->frameCounter;
}

void World::ProcessPendingDestroy() {
    SceneCleanupSystem::ProcessPending(*this, _impl->registry);
}

void World::ProcessPendingDestroy(const SceneCleanupHooks& hooks) {
    SceneCleanupSystem::ProcessPending(*this, _impl->registry, hooks);
}

void World::ReleaseSceneContents() {
    ReleaseSceneContents(SceneCleanupHooks {});
}

void World::ReleaseSceneContents(const SceneCleanupHooks& hooks) {
    SceneCleanupSystem::ClearAll(*this, _impl->registry, hooks);
    _impl->poseUploads.Clear();
    // Queued destroys and any surviving bodies retain their own shapes.
    _impl->physicsContext->ClearMeshShapeCache();
    _impl->eventBus.ClearEvents();
    if (_impl->prePhysicsGraph != nullptr) {
        _impl->prePhysicsGraph->ResetLocals();
    }
    if (_impl->fixedStepGraph != nullptr) {
        _impl->fixedStepGraph->ResetLocals();
    }
    if (_impl->updateGraph != nullptr) {
        _impl->updateGraph->ResetLocals();
    }
}

void World::ClearScene() {
    ReleaseSceneContents();
    _impl->physicsContext->ClearContactEvents();
    _impl->frameClock.ResetFixedAccumulator();
}

void World::AddEntityCleanupListener(EntityCleanupListener listener) {
    if (listener) {
        _impl->entityCleanupListeners.push_back(std::move(listener));
    }
}

void World::NotifyEntityCleanupListeners(std::span<const Entity> pendingDestroy, bool all) {
    const auto listeners = _impl->entityCleanupListeners;
    for (const auto& listener: listeners) {
        listener(pendingDestroy, all);
    }
}

} // namespace ZHLN
