// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Zahlen/Common.h>
#include <Zahlen/Config.hpp>
#include <Zahlen/Log.hpp>
#include <Zahlen/Core/Optional.hpp>
#include <Zahlen/Core/String.hpp>
#include <Zahlen/ECS/Entity.hpp>
#include <engine/FramePlan.hpp>
#include <engine/GameModule.hpp>
#include <engine/SystemContext.hpp>
#include <core/Error.hpp>
#include <Zahlen/Math/Geometry2D.hpp>
#include <Zahlen/Render/FrameResult.hpp>
#include <Zahlen/Render/RenderIDs.hpp>
#include "window/WindowInputReceiver.hpp"
#include <cstddef>
#include <cstdint>
#include <span>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <render/RenderOutcome.hpp>

namespace ZHLN {

class KernelSession;
class World;
// Renderer internals named here live in ZHLN::Renderer; the engine passes
// references to them around and never owns one.
namespace Renderer {
class RenderContext;
class FrameScope;
struct SceneData;
} // namespace Renderer
class PhysicsContext;
class AudioContext;
class AssetManager;
class Window;
class PlatformHost;
struct Camera;
struct EngineImpl;

namespace ECS {
class Registry;
template <typename Services>
class SystemGraph;
class EntityCommandBuffer;
class EventBus;
} // namespace ECS


// COM::Engine is the host-facing adapter and the only caller of the private
// frame-staging seam below. Declared, not included: no COM header (and so no
// Chain.hpp/<meta>) reaches this file.
namespace COM {
class Engine;
} // namespace COM

class ArticulationContext;
class InputContext;
struct CullingStats;
class Engine;
struct FrameContext;

class Engine {
  public:
    // Bespoke host work runs before Tick, outside the core frame plan.
    using FrameCallback = std::function<void(Engine&, float)>;

    // What runs around every fixed-timestep substep PhysicsSystem takes, inside
    // its accumulator loop and not once per frame.
    //
    // This is the physics lifecycle's extension point, which is why it is not
    // named after the one extension that uses it: the engine knows "between
    // substeps", not "characters". It is also why it cannot be a declared
    // FramePlan step. A step runs once per frame, at whatever frame dt arrived;
    // this runs per 1/60 s substep with the *fixed* dt, which is the whole point
    // for the character integration that uses it -- steering integrated at the
    // variable frame rate would make the controller's determinism depend on
    // present timing. Anything that only needs per-frame granularity belongs in
    // the plan instead.
    struct PhysicsSubstepHooks {
        void (*preStep)(Engine&, float fixedDt) = nullptr;
        void (*postStep)(Engine&)               = nullptr;
    };

    // The hooks GameModule.hpp declares, spelled here too because they are part
    // of this class's own API. Same types either way.
    using TeardownHook = ZHLN::TeardownHook;
    // Bulk extension systems run while marked components still exist. `all`
    // selects scene teardown rather than just PendingDestroy entities.
    using SceneCleanupPass = ZHLN::SceneCleanupPass;

    using DeviceLostCallback = std::function<void(Engine&)>;

    Engine();
    ~Engine();

    // `drainDevice` says whether the device is still alive when this runs. A
    // loss-recovery call passes false: the device is already gone, so asking it
    // to go idle would only wait on a dead queue. A deliberate reset
    // (IEngine::RecreateGraphicsDevice) passes true and gets a real WaitIdle
    // first -- otherwise it destroys swapchains, semaphores, pools and buffers
    // that the GPU is still executing against.
    auto HandleDeviceLost(bool drainDevice = false) noexcept -> std::expected<void, ErrorCode>;

    // The ambient sink the engine installs while it is alive: normally
    // ZHLN::ToSink(logger) from the host, empty when the caller only wants the
    // stderr default. The engine names no COM type; whoever owns the logger
    // keeps it alive, which is what makes the sink's gate and writer valid.
    static auto Create(const EngineConfig& cfg, ZHLN::LogSink ambientSink = {})
        -> std::expected<std::unique_ptr<Engine>, ErrorCode>;


    [[nodiscard]] auto IsRunning() const -> bool;
    void               ProcessEvents();

    void PollLateInput();

    // The windows this engine drives, as identities, primary first.
    // WindowID::Primary is always present, including in headless and TTY
    // sessions where there is no Window object behind it -- a frame iterates
    // this rather than a pointer list so those sessions still get their UI.
    // The list is stable until AddWindow/RemoveWindow.
    [[nodiscard]] auto WindowIDs() const noexcept -> std::span<const WindowID>;

    auto AddWindow(const String32& title, uint32_t width, uint32_t height, bool fullscreen) -> WindowID;
    void RemoveWindow(WindowID window);
    [[nodiscard]] auto AcquireTarget(WindowID window = WindowID::Primary) noexcept -> Renderer::FrameOutcome<FrameTarget>;
    [[nodiscard]] auto GetAcquiredTarget(WindowID window = WindowID::Primary) noexcept -> std::optional<FrameTarget>;

    // Direct engine-internal subsystem accessors.
    [[nodiscard]] auto Session() noexcept -> KernelSession&;
    [[nodiscard]] auto Session() const noexcept -> const KernelSession&;
    [[nodiscard]] auto GetWorld() noexcept -> World&;
    [[nodiscard]] auto GetWorld() const noexcept -> const World&;
    [[nodiscard]] auto Render() noexcept -> Renderer::RenderContext&;
    [[nodiscard]] auto Render() const noexcept -> const Renderer::RenderContext&;
    [[nodiscard]] auto Physics() noexcept -> PhysicsContext&;
    [[nodiscard]] auto Physics() const noexcept -> const PhysicsContext&;
    [[nodiscard]] auto Audio() noexcept -> AudioContext&;
    [[nodiscard]] auto Audio() const noexcept -> const AudioContext&;
    [[nodiscard]] auto Assets() noexcept -> AssetManager&;
    [[nodiscard]] auto Assets() const noexcept -> const AssetManager&;
    [[nodiscard]] auto Scene() noexcept -> Renderer::SceneData&;
    [[nodiscard]] auto Scene() const noexcept -> const Renderer::SceneData&;
    [[nodiscard]] auto Registry() noexcept -> ECS::Registry&;
    [[nodiscard]] auto Registry() const noexcept -> const ECS::Registry&;
    [[nodiscard]] auto Input(WindowID window = WindowID::Primary) noexcept -> InputContext&;
    [[nodiscard]] auto Input(WindowID window = WindowID::Primary) const noexcept -> const InputContext&;

    [[nodiscard]] auto CullingStatsSnapshot() const noexcept -> CullingStats;
    void               ResetCullingStats() noexcept;
    void               SetCullingEnabled(bool enabled) noexcept;
    void               SetFreezeFrustum(bool freeze) noexcept;
    [[nodiscard]] auto PhysicsDrawMode() const noexcept -> int;
    void               SetPhysicsDrawMode(int mode) noexcept;
    [[nodiscard]] auto Configuration() const noexcept -> const EngineConfig&;
    // In-frame mutations are recorded here, played back at MainECBPlayback and
    // cleaned up by SceneCleanup. Systems declare EntityCommandBuffer& instead.
    [[nodiscard]] auto Commands() noexcept -> ECS::EntityCommandBuffer&;

    // This execution's clock, interpolation state and scratch pool. Engine
    // services are not part of it: they belong to the graphs, bound once (see
    // InitializeSystemGraphs). Alpha comes from Clock::ConsumeFixedSteps.
    auto MakeFrame(float dt, FrameAlpha alpha) -> Frame;

    // Hand every worker's scratch arena back. Called at the start of each graph,
    // where no system is running: the memory the previous graph's systems were
    // handed stops being valid here.
    void ResetWorkerScratch() noexcept;

    // Already compiled during initialization / module installation. Reading
    // these references never registers systems or resets Local<T> state.
    auto               GetUpdateGraph() -> SimGraph&;
    auto               GetRenderGraph() -> RenderGraph&;
    auto               GetEventBus() noexcept -> ECS::EventBus&;
    [[nodiscard]] auto GetEventBus() const noexcept -> const ECS::EventBus&;
    // Run the batched cleanup pass now (normally after ECB playback each frame).
    void ProcessPendingDestroy();
    // Release every scene-owned resource before clearing the registry/ECB.
    void ClearScene();
    // Register an extra bulk cleanup system once per Engine, not per entity.
    auto AddSceneCleanupPass(SceneCleanupPass pass) -> bool;
    void RunSceneCleanupPasses(bool all);

    [[nodiscard]] auto GetVisibleEntities() const noexcept -> std::span<const Entity>;
    [[nodiscard]] auto GetVisibleShadowEntities() const noexcept -> std::span<const Entity>;

    // Scene teardown: the culling output belongs to the last frame, so clearing
    // the scene has to invalidate it. Explicit operation, not a mutable
    // container handed to the caller.
    void ClearVisibilityLists() noexcept;

    // One window's drawable state for one frame: which window, which acquired
    // image, how big, and which frame index. The engine builds this, so a host
    // never acquires a target itself and never holds a Window& across a frame.
    struct WindowRenderView {
        WindowID   id;
        FrameTarget target;
        Extent2D   size;
        uint32_t   frameIndex;
    };

    // Per-window draw hook: called once per window, per frame, inside that
    // window's acquired frame, after the engine's own render step. This is what
    // a preview viewport, a second camera or a debug overlay draws through, and
    // it is how one engine drives several windows in one Tick.
    using WindowDrawCallback = std::function<void(Engine&, const WindowRenderView&, Renderer::FrameScope&)>;
    void SetWindowDrawCallback(WindowID window, WindowDrawCallback callback);
    [[nodiscard]] auto GetWindowDrawCallback(WindowID window) const noexcept -> ZHLN::Optional<const WindowDrawCallback&>;

    // Host-owned, per-engine state (also used by the glTF inspector).
    [[nodiscard]] auto GetGameState() const -> void*;
    void               SetGameState(void* state);
    [[nodiscard]] auto GetCurrentFrame() const noexcept -> uint64_t;

    void AddDeviceLostCallback(DeviceLostCallback callback);

    // --- Composition ---------------------------------------------------------
    //
    // What a module contributes arrives here, because installing one is an act
    // the application performs -- not something a module does to the engine on
    // its way past. Installing:
    //
    //   * composes the module's declared frame steps into the frame plan, which
    //     is all-or-nothing and reports FramePlanError::AnchorMissing rather
    //     than placing a step somewhere it was not asked to be;
    //   * registers the module's components (idempotent; families survive a
    //     scene reset);
    //   * records the module, so its graph systems, scene cleanup, teardown and
    //     script verbs are applied by the engine-owned lifecycle that needs them
    //     and so the composition can be reported.
    //
    // A failure leaves nothing half-applied: the plan is untouched and no
    // components are registered.
    [[nodiscard]] auto InstallModule(const Module& module) -> std::expected<void, FramePlanError>;

    // What the application installed, in install order. Read-only: the engine
    // keeps these as the record of the composition, not as a registry of
    // callbacks to replay.
    [[nodiscard]] auto GetInstalledModules() const noexcept -> std::span<const Module>;

    // The frame schedule as data, for diagnostics and profilers. Read-only:
    // the plan is mutated only by InstallModule(const Module&), which composes
    // a module's declared steps all-or-nothing against core's anchors.
    [[nodiscard]] auto Steps() const noexcept -> std::span<const FrameStep>;

    void               PushKinematicPose(uint32_t jointOffset, std::span<const Mat4x4> modelJoints);
    void               SetPhysicsSubstepHooks(PhysicsSubstepHooks hooks);
    [[nodiscard]] auto GetPhysicsSubstepHooks() const noexcept -> const PhysicsSubstepHooks&;

    [[nodiscard]] auto Services() noexcept -> ECS::ExtensionServices&;
    [[nodiscard]] auto Services() const noexcept -> const ECS::ExtensionServices&;

    template <typename T, typename... Args>
    auto EmplaceService(Args&&... args) -> T& {
        return Services().Emplace<T>(std::forward<Args>(args)...);
    }

    template <typename T>
    [[nodiscard]] auto Service() noexcept -> ZHLN::Optional<T&> {
        return Services().Get<T>();
    }

    template <typename T>
    [[nodiscard]] auto Service() const noexcept -> ZHLN::Optional<const T&> {
        return Services().Get<T>();
    }

    void AddTeardownHook(TeardownHook hook);

    [[nodiscard]] auto DeviceLostCallbackCount() const noexcept -> size_t;
    [[nodiscard]] auto DeviceGeneration() const noexcept -> uint64_t;

    [[nodiscard]] auto ProvokeDeviceLost() -> std::expected<void, ErrorCode>;

    [[nodiscard]] auto Tick(float dt) -> std::expected<void, ErrorCode>;

    // The frame cap lives with the pacing that reads it every frame, not in
    // a creation struct: it is a runtime value, and Run() re-evaluates it on
    // each iteration. 0 disables the cap.
    // The frame cap lives in EngineImpl, seeded from EngineConfig at
    // creation and re-read by the loop every frame. 0 disables it.
    void               SetMaxFramesPerSecond(uint32_t fps) noexcept;
    [[nodiscard]] auto MaxFramesPerSecond() const noexcept -> uint32_t;


    // Best-effort diagnostic snapshot (engine summary, active camera + SIMD
    // frustum planes, and physics body/contact trace) exposed for caller-owned
    // crash/signal handlers without exposing Engine internals.
    void TraceDiagnostics() const noexcept;

    // The composition root's install pass, run once the engine exists and before
    // the first scene. It names the modules the engine runs with; the engine
    // cannot name them itself (ARCHITECTURE.md 1.2).
    using ModuleInstaller = void (*)(Engine&);
    using EventPoller     = void (*)(Engine&);
    // Low-level runner for custom hosts. The optional event poller is an
    // explicit frame seam (not a lifecycle hook smuggled through EngineConfig).
    static auto
        Run(const EngineConfig& config = {}, FrameCallback onFrame = nullptr, ModuleInstaller installModules = nullptr, EventPoller pollEvents = nullptr)
            -> std::expected<void, ErrorCode>;

  private:
    friend class COM::Engine;

    static auto EvaluateInput(Engine& engine, float dt, const FrameContext& ctx) -> std::expected<void, ErrorCode>;
    static auto Present(Engine& engine, float dt, const FrameContext& ctx) -> std::expected<void, ErrorCode>;

    // Consume window-input resize notifications during the event pump. The
    // application and bespoke hosts never need to inspect ECS resize flags.
    void SynchronizeResize();

    // Bind services and compile both graphs during InitInternal. Module
    // installation explicitly rebuilds them; getters and Tick only consume.
    void InitializeSystemGraphs();

    void ReleaseSceneContents();

    // COM::IFramePipeline is the explicit host staging capability. The native
    // all-in-one Tick uses these same operations; no extension callbacks stored.
    auto               AdvanceFrame(float dt) -> std::expected<void, ErrorCode>;
    auto               FinishFrame() -> std::expected<void, ErrorCode>;
    auto               CancelFrame() -> std::expected<void, ErrorCode>;
    [[nodiscard]] auto FramePending() const noexcept -> bool;

    // Core's own frame steps, placed once. Not a scene-reset concern: the plan a
    // module composed into has to survive a scene rebuild, and rebuilding it per
    // scene is what used to accumulate duplicate steps.
    void EnsureFramePlan();

    auto InitInternal(const EngineConfig& cfg, ZHLN::LogSink ambientSink) -> std::expected<void, ErrorCode>;

    std::unique_ptr<EngineImpl> _impl;
};

// Mark an entity and its hierarchy for the Engine's batched scene cleanup.
// Components remain readable until ProcessPendingDestroy/SceneCleanup runs.
void DespawnEntity(Engine& engine, Entity entity);

} // namespace ZHLN
