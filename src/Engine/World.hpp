// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Zahlen/Common.h>
#include <Zahlen/Config.hpp>
#include <Zahlen/Core/Optional.hpp>
#include <Zahlen/ECS/Entity.hpp>
#include <Zahlen/Engine/Clock.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include <Core/Error.hpp>
#include <Engine/Frame.hpp>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <span>

namespace ZHLN {
namespace COM {
class LogicWorld;
class SystemSchedulerAdapter;
}

class PhysicsContext;
class ArticulationContext;
class AudioContext;
class InputContext;
class PoseUploadQueue;
struct SimServices;
struct SceneCleanupHooks;

namespace ECS {
class Registry;
template <typename Services>
class SystemGraph;
class EntityCommandBuffer;
class EventBus;
class ExtensionServices;
}

using SimGraph = ECS::SystemGraph<SimServices>;

class World {
  public:
    using EntityCleanupListener = std::function<void(std::span<const Entity>, bool)>;

    struct SubstepHooks {
        void* userData                            = nullptr;
        void (*preStep)(void* userData, float dt) = nullptr;
        void (*postStep)(void* userData)          = nullptr;
    };

    // Worlds default to routing ECB destruction through MarkPendingDestroy so
    // ProcessPendingDestroy notifies cleanup listeners and bulk-releases physics.
    static auto Create(const PhysicsConfig& physicsConfig, bool deferECBDestroy = true)
        -> std::expected<std::unique_ptr<World>, ErrorCode>;

    ~World();

    World(const World&)                    = delete;
    auto operator=(const World&) -> World& = delete;

    void BindHostServices(ZHLN::Optional<AudioContext&> audio, ZHLN::Optional<InputContext&> input) noexcept;

    auto               GetPhysics() -> PhysicsContext&;
    [[nodiscard]] auto GetPhysics() const -> const PhysicsContext&;
    // No camera accessor here. The main camera is a component on the entity
    // carrying MainCameraTagComponent. Engine callers resolve it through the
    // entity capability; scheduled systems declare the components they read.

    auto               GetMainECB() -> ECS::EntityCommandBuffer&;
    auto               GetEventBus() noexcept -> ECS::EventBus&;
    [[nodiscard]] auto GetEventBus() const noexcept -> const ECS::EventBus&;
    // No GetInput() here. The World does not own input -- an owning Engine
    // binds its optional InputContext& into SimServices via BindHostServices.

    auto               GetArticulationContext() -> ArticulationContext&;
    [[nodiscard]] auto GetArticulationContext() const -> const ArticulationContext&;

    auto PoseUploads() noexcept -> PoseUploadQueue&;
    void PushKinematicPose(uint32_t jointOffset, std::span<const Mat4x4> modelJoints);

    [[nodiscard]] auto Services() noexcept -> ECS::ExtensionServices&;
    [[nodiscard]] auto Services() const noexcept -> const ECS::ExtensionServices&;

    auto GetPrePhysicsGraph() -> SimGraph&;
    auto GetFixedStepGraph() -> SimGraph&;
    auto GetUpdateGraph() -> SimGraph&;

    auto MakeFrame(float dt, FrameAlpha alpha) -> Frame;
    void ResetWorkerScratch() noexcept;

    [[nodiscard]] auto GetClock() noexcept -> Clock&;
    [[nodiscard]] auto GetClock() const noexcept -> const Clock&;
    [[nodiscard]] auto ConsumeFixedSteps(float dt) noexcept -> FixedStepBatch;
    [[nodiscard]] auto GetCurrentFrame() const noexcept -> uint64_t;
    void               IncrementFrameCounter() noexcept;

    void RunPrePhysics(float dt, FrameAlpha alpha);
    void StepPhysics(float dt, uint32_t fixedSteps, FrameAlpha alpha);
    void StepPhysics(float dt, uint32_t fixedSteps, FrameAlpha alpha, const SubstepHooks& hooks);
    void RunUpdate(float dt, FrameAlpha alpha);
    void PlaybackCommands();
    void UpdateTransformHistory(float dt, FrameAlpha alpha);

    // Runs one complete standalone fixed-step simulation tick: event-buffer swap,
    // PrePhysics, fixed-step physics (CharacterMotorSystem, impulse commit,
    // FixedStep graph, Jolt substep), UpdateGraph, main ECB playback,
    // SceneCleanup, and transform history, then clears unpublished pose uploads
    // and advances the frame counter.
    void Advance(float dt);

    void ProcessPendingDestroy();
    void ProcessPendingDestroy(const SceneCleanupHooks& hooks);
    void ReleaseSceneContents();
    void ReleaseSceneContents(const SceneCleanupHooks& hooks);
    void ClearScene();

    void AddEntityCleanupListener(EntityCleanupListener listener);
    void NotifyEntityCleanupListeners(std::span<const Entity> pendingDestroy, bool all);

  private:
    friend class Engine;
    friend class COM::LogicWorld;
    friend class COM::SystemSchedulerAdapter;
    auto               GetRegistry() -> ECS::Registry&;
    [[nodiscard]] auto GetRegistry() const -> const ECS::Registry&;

    World() = default;

    struct Impl;
    std::unique_ptr<Impl> _impl;
};

}
