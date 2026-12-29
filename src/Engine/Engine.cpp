// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Errors.hpp"
#include "System/Culling.hpp"
#include "Globals.hpp"
#include "Hierarchy.hpp"
#include <Input/InputContext.hpp>
#include "KernelSession.hpp"
#include "Platform.hpp"
#include "System/PrimaryCamera.hpp"
#include "System/Render.hpp"
#include "System/SceneCleanup.hpp"
#include "SystemWiring.hpp"
#include <Audio/Audio.hpp>
#include <Zahlen/COM/FrameTypes.hpp>
#include <Zahlen/Core/COM/Ref.hpp>
#include <Core/Arena.hpp>
#include "Diagnostics/Internal.hpp"
#include <Zahlen/Core/HashMap.hpp>
#include <Core/Trace.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Core/ErrorCode.hpp>
#include <ECS/ECS.hpp>
#include <ECS/EntityCommandBuffer.hpp>
#include <ECS/EventBus.hpp>
#include <ECS/SystemGraph.hpp>
#include <Zahlen/Engine/Clock.hpp>
#include <Engine/Engine.hpp>
#include <Engine/Frame.hpp>
#include <Engine/FramePlan.hpp>
#include <Engine/PoseUploads.hpp>
#include <Engine/SceneResources.hpp>
#include <Engine/CameraHistory.hpp>
#include <Engine/VisibilityState.hpp>
#include <Engine/World.hpp>
#include <Zahlen/Input/Input.hpp>
#include <Core/EngineLog.hpp>
#include <Zahlen/Math/Camera.hpp>
#include <Physics/Physics.hpp>
#include <Render/Render.hpp>
#include <Threading/TaskSystem.hpp>
#include <Threading/Thread.hpp>
#include <Window/PlatformHost.hpp>
#include <Window/Window.hpp>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>
#include "Engine/Log.hpp"
#include <Render/Outcome.hpp>

namespace ZHLN {

struct EngineImpl {
    // The session owns World, the renderer and audio, and restores the
    // Layer-0 sink this engine replaced when it is destroyed. The Logger it
    // borrowed is the host's (or COM::Engine's) and is never held here: the
    // engine only receives the plain LogSink above. Declaration order still
    // matters -- kernel first, so everything it owns tears down before
    // anything else in the engine does.
    std::unique_ptr<KernelSession> kernel;
    std::unique_ptr<World>         world;

    // Host-owned custom draw hooks, keyed by stable window identity.
    ZHLN::HashMap<WindowID, Engine::WindowDrawCallback> windowDrawCallbacks;
    uint64_t                                            deviceGeneration = 0;

    // Core frame timeline built once at startup.
    FramePlan framePlan;
    bool      framePlanBuilt = false;

    Engine::PhysicsSubstepHooks           physicsSubstepHooks;
    std::vector<Engine::SceneCleanupPass> sceneCleanupPasses;
    std::vector<GamepadConnectionEvent>   pendingHotplugEvents;

    enum class FrameStage { Idle, Advancing, Ready, Rendering };
    FrameStage   frameStage = FrameStage::Idle;
    FramePlan    activeFramePlan;
    FrameContext activeFrameContext;
    float        activeFrameDt = 0;
    size_t       frameBoundary = 0;

    Renderer::SceneData sceneData;
    VisibilityState     visibility;
    CameraHistory       cameraHistory;
    CullingStats        cullingStats {};
    int                 physicsDrawMode = 0;

    // Bound once during InitInternal once the world and kernel exist; graph
    // getters never initialize or rebuild the graph.
    std::unique_ptr<RenderServices> renderServices;
    std::unique_ptr<RenderGraph>    renderGraph;

    void*             gameState = nullptr;
    std::atomic<bool> deviceLost {false};
    std::atomic_flag  fatalLossLogged {};
    String64          cachedRendererName {};
    String256         cachedGpuName {};
    EngineConfig      config;
};

void Engine::TraceDiagnostics() const noexcept {
    const auto writeSection = [](std::string_view title) noexcept {
        auto header = ZHLN::Format("\n{}--- {} STATE ---{}\n", Color::Cyan, title, Color::Reset);
        Diagnostics::WriteDiagnosticError(header.string_view());
    };

    writeSection("ENGINE");
    ZHLN::Trace(*this);

    if (_impl == nullptr || _impl->world == nullptr) {
        return;
    }

    writeSection("CAMERA DEEP");
    auto&      world   = *_impl->world;
    const auto primary = ResolvePrimaryCamera(world.GetRegistry());

    if (primary) {
        const auto& cam       = *primary->component;
        auto          cam_pos = ZHLN::Format("  Position:  ({}, {}, {})\n", cam.position.x, cam.position.y, cam.position.z);
        auto          cam_dir = ZHLN::Format("  Direction: Yaw: {}, Pitch: {}\n", cam.yaw.value, cam.pitch.value);
        Diagnostics::WriteDiagnosticError(cam_pos.string_view());
        Diagnostics::WriteDiagnosticError(cam_dir.string_view());
    } else {
        Diagnostics::WriteDiagnosticError("  (no main camera entity)\n");
    }

    Frustum    f {};
    const bool frozen = CullingStatsSnapshot().FreezeFrustum;
    if (primary) {
        const auto* frame = _impl->cameraHistory.Find(primary->entity);
        f.Update(frozen || frame == nullptr ? _impl->visibility.FrozenViewProj() : frame->viewProj);
    }
    auto        frust_hdr = ZHLN::Format("\n{}--- FRUSTUM PLANE EQUATIONS (SIMD DECODED) ---{}\n", Color::Cyan, Color::Reset);
    const char* names[]   = {"Left  ", "Right ", "Top   ", "Bottom", "Near  ", "Far   "};
    Diagnostics::WriteDiagnosticError(frust_hdr.string_view());

    for (int i = 0; i < 6; ++i) {
        const int block     = i / 4;
        const int lane      = i % 4;
        auto      plane_str = ZHLN::Format(
            "  Plane {}: [{}x {}y {}z] offset: {}\n", names[i], f.mX[static_cast<size_t>(block)][static_cast<size_t>(lane)], f.mY[static_cast<size_t>(block)][static_cast<size_t>(lane)], f.mZ[static_cast<size_t>(block)][static_cast<size_t>(lane)], f.mW[static_cast<size_t>(block)][static_cast<size_t>(lane)]
        );
        Diagnostics::WriteDiagnosticError(plane_str.string_view());
    }

    ZHLN::Dump(f);

    writeSection("PHYSICS");
    world.GetPhysics().TraceDiagnostics();
}

Engine::Engine(): _impl(nullptr) {
}

void Engine::CacheRenderInfo() noexcept {
    if (_impl == nullptr || _impl->kernel == nullptr) {
        return;
    }
    const RenderInfo info     = _impl->kernel->GetRenderContext().GetInfo();
    _impl->cachedRendererName = String64(info.rendererName);
    _impl->cachedGpuName      = String256(info.gpuName);
}

void Engine::EnterFatalDeviceLost(const bool emitObservedChannel, const std::optional<ErrorCode> recoveryError) noexcept {
    if (_impl == nullptr) {
        return;
    }
    _impl->deviceLost.store(true, std::memory_order_release);
    if (_impl->kernel != nullptr) {
        auto& rc = _impl->kernel->GetRenderContext();
        rc.MarkDeviceLost();
        rc.DumpDeviceFaultReport();
    }
    if (!_impl->fatalLossLogged.test_and_set(std::memory_order_acq_rel)) {
        if (emitObservedChannel) {
            if (_impl->config.deviceLostPolicy == DeviceLostPolicy::Terminate) {
                kDeviceLostLog.Error("device lost; DeviceLostPolicy::Terminate is active, closing the engine");
            } else {
                kDeviceLostLog.Error("device lost; closing the engine");
            }
        }
        const char* policyName =
            _impl->config.deviceLostPolicy == DeviceLostPolicy::Terminate ? "Terminate" : "Recover";
        const char* sinkStatus = _impl->config.crashDumpSink != nullptr ? "configured" : "none";
        if (recoveryError.has_value()) {
            kLog.Error(
                "Fatal GPU device loss (gpu='{}', renderer='{}', policy={}, crashDumpSink={}, recoveryError={}); engine is now inert and closing.",
                std::string_view(_impl->cachedGpuName), std::string_view(_impl->cachedRendererName), policyName, sinkStatus, *recoveryError
            );
        } else {
            kLog.Error(
                "Fatal GPU device loss (gpu='{}', renderer='{}', policy={}, crashDumpSink={}); engine is now inert and closing.",
                std::string_view(_impl->cachedGpuName), std::string_view(_impl->cachedRendererName), policyName, sinkStatus
            );
        }
    }
    if (_impl->kernel != nullptr) {
        _impl->kernel->CloseWindow();
    }
}

auto Engine::SyncPendingDeviceLost() noexcept -> bool {
    if (_impl == nullptr) {
        return false;
    }
    if (_impl->deviceLost.load(std::memory_order_acquire)) {
        return true;
    }
    if (_impl->kernel != nullptr && _impl->kernel->GetRenderContext().IsLost()) {
        EnterFatalDeviceLost(/*emitObservedChannel=*/true);
        return true;
    }
    return false;
}

auto Engine::IsDeviceLost() const noexcept -> bool {
    return _impl != nullptr && _impl->deviceLost.load(std::memory_order_acquire);
}

auto Engine::GetDeviceLostPolicy() const noexcept -> DeviceLostPolicy {
    return _impl != nullptr ? _impl->config.deviceLostPolicy : DeviceLostPolicy::Recover;
}

auto Engine::HandleDeviceLost(const bool drainDevice) noexcept -> std::expected<void, ErrorCode> {
    // Transient compute-skinning scratch buffers are recreated lazily by
    // RenderSystem on the next frame; destroy them before extraction so they do
    // not linger in the virtual resource table.
    auto&      reg       = _impl->world->GetRegistry();
    const bool hasRender = _impl->kernel->HasRenderContext();
    for (auto& skeleton: reg.GetRawArray<Components::SkeletalMeshComponent>()) {
        if (hasRender && skeleton.skinnedScratch != BufferID {}) {
            _impl->kernel->GetRenderContext().DestroyBuffer(skeleton.skinnedScratch);
        }
        skeleton.skinnedScratch     = BufferID {};
        skeleton.scratchVertexCount = 0;
    }

    if (auto rebuilt = _impl->kernel->HandleDeviceLost(drainDevice); !rebuilt) {
        return std::unexpected(rebuilt.error());
    }
    ++_impl->deviceGeneration;
    CacheRenderInfo();
    // RenderServices stores references and the graph holds a reference to the
    // bundle. Reconstruct the bundle in place after a successful replacement:
    // this rebinds the renderer without rebuilding either graph (and losing
    // graph-local state). Recovery runs outside graph execution.
    if (_impl->renderServices != nullptr) {
        std::destroy_at(_impl->renderServices.get());
        std::construct_at(_impl->renderServices.get(), RenderServices {
            .render        = _impl->kernel->GetRenderContext(),
            .scene         = _impl->sceneData,
            .input         = _impl->kernel->InputFor(),
            .extensions    = _impl->world->Services(),
            .cullingStats  = _impl->cullingStats,
            .visibility    = _impl->visibility,
            .cameraHistory = _impl->cameraHistory,
        });
    }
    // Live virtualized GPU handles, morph/joint palettes, settings, viewport,
    // and environment radiance were already restored inside HandleDeviceLost,
    // so callers keep their existing IDs without device-lost callbacks.
    return {};
}

auto Engine::Create(const EngineConfig& cfg, const ZHLN::LogSink ambientSink)
    -> std::expected<std::unique_ptr<Engine>, ErrorCode> {
    auto instance = std::unique_ptr<Engine>(new (std::nothrow) Engine());
    if (!instance) {
        return std::unexpected(EngineInitError::EngineAllocationFailed);
    }

    if (auto result = instance->InitInternal(cfg, ambientSink); !result) {
        return std::unexpected(result.error());
    }
    return instance;
}

auto Engine::InitInternal(const EngineConfig& cfg, const ZHLN::LogSink ambientSink) -> std::expected<void, ErrorCode> {
    ZHLN::Fiber::InitMainThread();

    _impl         = std::make_unique<EngineImpl>();
    _impl->config = cfg;

    auto world_res = World::Create(cfg.physics, true);
    if (!world_res) {
        return std::unexpected(world_res.error());
    }
    _impl->world = std::move(world_res.value());

    auto kernel_res = KernelSession::Create(cfg, ambientSink);
    if (!kernel_res) {
        return std::unexpected(kernel_res.error());
    }
    _impl->kernel = std::move(kernel_res.value());
    CacheRenderInfo();

    _impl->kernel->InputFor().SetRumbleSink(
        [](void* userdata, GamepadSlot slot, const GamepadRumble& rumble) noexcept { static_cast<PlatformHost*>(userdata)->SetGamepadRumble(slot, rumble); },
        &_impl->kernel->GetPlatformHost()
    );

    // Core's steps, components, baseline world entities and system graphs are
    // wired here so an Engine returned by Create() is immediately ready to run.
    SeedBaselineScene(Registry());
    EnsureFramePlan();
    InitializeSystemGraphs();

    return {};
}

Engine::~Engine() {
    if (_impl == nullptr) {
        return;
    }

    if (_impl->kernel != nullptr && _impl->world != nullptr) {
        // Release external handles while both the World and KernelSession still live.
        // The World destructor can safely clear its already-empty registry.
        ReleaseSceneContents();
    }

    _impl->renderGraph.reset();
    _impl->renderServices.reset();
    _impl->world.reset();
    _impl->kernel.reset();
}

auto Engine::IsRunning() const -> bool {
    if (_impl->deviceLost.load(std::memory_order_acquire)) {
        return false;
    }
    return _impl->kernel->IsRunning();
}

void Engine::ProcessEvents() {
    auto& input = _impl->kernel->InputFor();
    _impl->kernel->BeginInputFrame();
    _impl->kernel->ProcessEvents();
    SynchronizeResize();
    input.RefreshActionsForCurrentFrame();
    FlushInputHotplugEvents();
}

void Engine::SynchronizeResize() {
    if (_impl->deviceLost.load(std::memory_order_acquire)) {
        (void)_impl->kernel->ConsumePendingResize();
        return;
    }
    const auto resized = _impl->kernel->ConsumePendingResize();
    if (!resized) {
        return;
    }
    const Extent2D actual = _impl->kernel->GetPlatformHost().GetSize();
    if (resized->width != actual.width || resized->height != actual.height) {
        // Headless/TTY receivers can submit a size without a primary-window
        // extent change; windowed targets were already handled by the KernelSession.
        _impl->kernel->GetRenderContext().SetResolution(*resized);
    }
}

void Engine::FlushInputHotplugEvents() {
    _impl->kernel->InputFor().DrainHotplugEvents(_impl->pendingHotplugEvents);
    if (_impl->pendingHotplugEvents.empty()) {
        return;
    }
    auto& bus = _impl->world->GetEventBus();
    for (const GamepadConnectionEvent& ev : _impl->pendingHotplugEvents) {
        bus.Push<GamepadConnectionEvent>(ev);
    }
    _impl->pendingHotplugEvents.clear();
}

void Engine::PollLateInput() {
    _impl->kernel->ProcessEvents();
    SynchronizeResize();
    _impl->kernel->InputFor().RefreshActionsForCurrentFrame();
    FlushInputHotplugEvents();
}

auto Engine::GetCurrentFrame() const noexcept -> uint64_t {
    return _impl->world->GetCurrentFrame();
}

auto Engine::AddWindow(const String32& title, uint32_t width, uint32_t height, bool fullscreen) -> WindowID {
    if (IsDeviceLost()) {
        return WindowID {};
    }
    return _impl->kernel->AddWindow(title, width, height, fullscreen);
}
void Engine::RemoveWindow(WindowID window) {
    if (window == WindowID::Primary) return;
    _impl->windowDrawCallbacks.Erase(window);
    _impl->kernel->RemoveWindow(window);
}
auto Engine::WindowIDs() const noexcept -> std::span<const WindowID> { return _impl->kernel->WindowIDs(); }
auto Engine::AcquireTarget(WindowID window) noexcept -> Renderer::FrameOutcome<FrameTarget> { return _impl->kernel->AcquireTarget(window); }
auto Engine::GetAcquiredTarget(WindowID window) noexcept -> std::optional<FrameTarget> { return _impl->kernel->GetAcquiredTarget(window); }

// --- Direct internal subsystem accessors -------------------------------------

auto Engine::Session() noexcept -> KernelSession& { return *_impl->kernel; }
auto Engine::Session() const noexcept -> const KernelSession& { return *_impl->kernel; }
auto Engine::GetWorld() noexcept -> World& { return *_impl->world; }
auto Engine::GetWorld() const noexcept -> const World& { return *_impl->world; }
auto Engine::Render() noexcept -> Renderer::Context& { return _impl->kernel->GetRenderContext(); }
auto Engine::Render() const noexcept -> const Renderer::Context& { return _impl->kernel->GetRenderContext(); }
auto Engine::Physics() noexcept -> PhysicsContext& { return _impl->world->GetPhysics(); }
auto Engine::Physics() const noexcept -> const PhysicsContext& { return _impl->world->GetPhysics(); }
auto Engine::Audio() noexcept -> AudioContext& { return _impl->kernel->GetAudioContext(); }
auto Engine::Audio() const noexcept -> const AudioContext& { return _impl->kernel->GetAudioContext(); }
auto Engine::Scene() noexcept -> Renderer::SceneData& { return _impl->sceneData; }
auto Engine::Scene() const noexcept -> const Renderer::SceneData& { return _impl->sceneData; }
auto Engine::Registry() noexcept -> ECS::Registry& { return _impl->world->GetRegistry(); }
auto Engine::Registry() const noexcept -> const ECS::Registry& { return _impl->world->GetRegistry(); }
auto Engine::Input() noexcept -> InputContext& { return _impl->kernel->InputFor(); }
auto Engine::Input() const noexcept -> const InputContext& { return _impl->kernel->InputFor(); }

auto Engine::CullingStatsSnapshot() const noexcept -> CullingStats {
    return _impl->cullingStats;
}
void Engine::ResetCullingStats() noexcept {
    _impl->cullingStats = {};
}
void Engine::SetCullingEnabled(bool enabled) noexcept {
    _impl->cullingStats.EnableCulling = enabled;
}
void Engine::SetFreezeFrustum(bool freeze) noexcept {
    _impl->cullingStats.FreezeFrustum = freeze;
}
auto Engine::PhysicsDrawMode() const noexcept -> int {
    return _impl->physicsDrawMode;
}
void Engine::SetPhysicsDrawMode(int mode) noexcept {
    _impl->physicsDrawMode = mode;
}
auto Engine::Configuration() const noexcept -> const EngineConfig& {
    return _impl->kernel->GetConfig();
}

auto Engine::EvaluateInput(Engine& engine, float, const FrameContext&) -> std::expected<void, ErrorCode> {
    auto& bus = engine._impl->world->GetEventBus();
    engine._impl->kernel->InputFor().RefreshActionsForCurrentFrame();
    engine.FlushInputHotplugEvents();
    // Promote pending events (previous frame + inter-frame + same-frame input
    // hotplug events) into the committed read buffer before physics / graphs.
    bus.SwapBuffersForFrame();
    return {};
}

auto Engine::Present(Engine& engine, float dt, const FrameContext&) -> std::expected<void, ErrorCode> {
    if (engine.SyncPendingDeviceLost()) {
        return std::unexpected(FrameResult::DeviceLost);
    }
    auto renderRes = RenderSystem::Update(engine, engine.Registry(), engine._impl->sceneData, engine._impl->world->PoseUploads(), dt);
    if (!renderRes && renderRes.error() == FrameResult::DeviceLost) {
        if (engine._impl->config.deviceLostPolicy == DeviceLostPolicy::Terminate) {
            engine.EnterFatalDeviceLost(/*emitObservedChannel=*/true);
            return std::unexpected(FrameResult::DeviceLost);
        }
        // One line and one DeviceLostCount increment per loss, emitted where the
        // loss is *observed*. Recovery is also reachable deliberately
        // (IEngine::RecreateGraphicsDevice on a healthy device), and a reset is not
        // a loss, so it must not look like one.
        kDeviceLostLog.Error("device lost; recreating the renderer");
        // The fault report is evidence of *this* loss and it dies with the device, so
        // it is taken here, in the observer, like the count. Recovery stays pure, and
        // a deliberate reset can no longer reach it: on a healthy device the dump
        // would report "0 fault reports" to stderr.
        engine.Render().DumpDeviceFaultReport();
        if (auto lostRes = engine.HandleDeviceLost(); !lostRes) {
            engine.EnterFatalDeviceLost(/*emitObservedChannel=*/false, lostRes.error());
            return std::unexpected(FrameResult::DeviceLost);
        }
    }
    return {};
}

namespace {
template <typename T>
void ReleaseSelected(Engine& engine, ECS::Query<T&, const Components::PendingDestroy> query, bool all) {
    const auto entities = query.template Entities<T>();
    if (entities.empty()) {
        return;
    }
    auto components = query.template Raw<T>();
    for (size_t i = 0; i < entities.size(); ++i) {
        if (all || query.template Get<Components::PendingDestroy>(entities[i]).has_value()) {
            SceneResources::Release(engine, components[i]);
        }
    }
}

struct EngineCleanupContext {
    Engine*                                      engine;
    const std::vector<Engine::SceneCleanupPass>* passes;
};

auto MakeEngineCleanupHooks(EngineCleanupContext& ctx) noexcept -> SceneCleanupHooks {
    return SceneCleanupHooks {
        .userData   = &ctx,
        .preCleanup = +[](void* raw, std::span<const Entity>, bool all) {
            const auto* c = static_cast<const EngineCleanupContext*>(raw);
            for (const auto pass: *c->passes) {
                pass(*c->engine, all);
            }
        },
        .postPhysics = +[](void* raw, ECS::Registry& registry, bool all) {
            const auto* c = static_cast<const EngineCleanupContext*>(raw);
            ReleaseSelected<Components::AudioSourceComponent>(
                *c->engine, ECS::Query<Components::AudioSourceComponent&, const Components::PendingDestroy> {registry}, all
            );
            ReleaseSelected<Components::SkeletalMeshComponent>(
                *c->engine, ECS::Query<Components::SkeletalMeshComponent&, const Components::PendingDestroy> {registry}, all
            );
        },
    };
}
} // namespace

void Engine::InitializeSystemGraphs() {
    auto& render = _impl->kernel->GetRenderContext();

    _impl->world->BindHostServices(_impl->kernel->GetAudioContext(), _impl->kernel->InputFor());

    _impl->renderServices = std::make_unique<RenderServices>(RenderServices {
        .render        = render,
        .scene         = _impl->sceneData,
        .input         = _impl->kernel->InputFor(),
        .extensions    = _impl->world->Services(),
        .cullingStats  = _impl->cullingStats,
        .visibility    = _impl->visibility,
        .cameraHistory = _impl->cameraHistory,
    });
    _impl->renderGraph = std::make_unique<RenderGraph>(_impl->world->GetRegistry(), *_impl->renderServices, &MarkPendingDestroy);

    BuildSystemGraphs(*this);
}

auto Engine::MakeFrame(float dt, FrameAlpha alpha) -> Frame {
    return _impl->world->MakeFrame(dt, alpha);
}

void Engine::ResetWorkerScratch() noexcept {
    _impl->world->ResetWorkerScratch();
}


auto Engine::GetPrePhysicsGraph() -> SimGraph& {
    return _impl->world->GetPrePhysicsGraph();
}

auto Engine::GetFixedStepGraph() -> SimGraph& {
    return _impl->world->GetFixedStepGraph();
}

auto Engine::GetUpdateGraph() -> SimGraph& {
    return _impl->world->GetUpdateGraph();
}

auto Engine::GetRenderGraph() -> RenderGraph& {
    return *_impl->renderGraph;
}
auto Engine::Commands() noexcept -> ECS::EntityCommandBuffer& {
    return _impl->world->GetMainECB();
}
auto Engine::GetEventBus() noexcept -> ECS::EventBus& {
    return _impl->world->GetEventBus();
}
auto Engine::GetEventBus() const noexcept -> const ECS::EventBus& {
    return _impl->world->GetEventBus();
}

void Engine::ProcessPendingDestroy() {
    EngineCleanupContext ctx {.engine = this, .passes = &_impl->sceneCleanupPasses};
    _impl->world->ProcessPendingDestroy(MakeEngineCleanupHooks(ctx));
}

void Engine::ReleaseSceneContents() {
    EngineCleanupContext ctx {.engine = this, .passes = &_impl->sceneCleanupPasses};
    _impl->world->ReleaseSceneContents(MakeEngineCleanupHooks(ctx));
    _impl->sceneData.Clear();
    Render().ClearImmediateDraws();
    ClearVisibilityLists();
    ResetCullingStats();
    SetPhysicsDrawMode(0);
    if (_impl->renderGraph != nullptr) {
        _impl->renderGraph->ResetLocals();
    }
}

void Engine::ClearScene() {
    // A replacement between stages invalidates this frame's visibility/history
    // inputs. Consume its simulation once, without rendering the replacement.
    if (FramePending())
        (void) CancelFrame();
    _impl->cameraHistory.Clear();
    ReleaseSceneContents();
    SeedBaselineScene(Registry());
}

auto Engine::AddSceneCleanupPass(SceneCleanupPass pass) -> bool {
    if (pass == nullptr || std::find(_impl->sceneCleanupPasses.begin(), _impl->sceneCleanupPasses.end(), pass) != _impl->sceneCleanupPasses.end()) {
        return false;
    }
    _impl->sceneCleanupPasses.push_back(pass);
    return true;
}

void Engine::AddEntityCleanupListener(EntityCleanupListener listener) {
    _impl->world->AddEntityCleanupListener(std::move(listener));
}

void Engine::RunSceneCleanupPasses(std::span<const Entity> pendingDestroy, bool all) {
    for (const auto pass: _impl->sceneCleanupPasses) {
        pass(*this, all);
    }
    _impl->world->NotifyEntityCleanupListeners(pendingDestroy, all);
}

void Engine::ClearVisibilityLists() noexcept {
    _impl->visibility.Clear();
}

auto Engine::GetVisibleEntities() const noexcept -> std::span<const Entity> {
    return _impl->visibility.Visible();
}
auto Engine::GetVisibleShadowEntities() const noexcept -> std::span<const Entity> {
    return _impl->visibility.ShadowVisible();
}
auto Engine::FrozenViewProj() const noexcept -> const Mat4x4& {
    return _impl->visibility.FrozenViewProj();
}
auto Engine::CameraHistoryView() const noexcept -> const CameraHistory& {
    return _impl->cameraHistory;
}

auto Engine::GetGameState() const -> void* {
    return _impl->gameState;
}
void Engine::SetGameState(void* state) {
    _impl->gameState = state;
}

auto Engine::GetWindowDrawCallback(WindowID window) const noexcept -> ZHLN::Optional<const WindowDrawCallback&> {
    return _impl->windowDrawCallbacks.Find(window);
}

void Engine::SetWindowDrawCallback(WindowID window, WindowDrawCallback callback) {
    if (callback) {
        _impl->windowDrawCallbacks.Insert(window, std::move(callback));
    } else {
        _impl->windowDrawCallbacks.Erase(window);
    }
}

auto Engine::DeviceGeneration() const noexcept -> uint64_t {
    return _impl->deviceGeneration;
}

auto Engine::Steps() const noexcept -> std::span<const FrameStep> {
    if (_impl == nullptr) {
        return {};
    }
    return _impl->framePlan.Steps();
}

void Engine::EnsureFramePlan() {
    if (_impl->framePlanBuilt) {
        return;
    }
    _impl->framePlanBuilt = true;
    BuildCoreFramePlan(_impl->framePlan, &Engine::Present, &Engine::EvaluateInput);
}

void Engine::SetPhysicsSubstepHooks(PhysicsSubstepHooks hooks) {
    _impl->physicsSubstepHooks = hooks;
}

auto Engine::GetPhysicsSubstepHooks() const noexcept -> const PhysicsSubstepHooks& {
    return _impl->physicsSubstepHooks;
}

auto Engine::Services() noexcept -> ECS::ExtensionServices& {
    return _impl->world->Services();
}

auto Engine::Services() const noexcept -> const ECS::ExtensionServices& {
    return _impl->world->Services();
}

// The test hook. Recovery only runs when the provoked submission *reports* the
// loss: a dispatch that is accepted while the device dies asynchronously returns
// success here, and the loss surfaces on a later frame like any other.
auto Engine::ProvokeDeviceLost() -> std::expected<void, ErrorCode> {
    if (SyncPendingDeviceLost()) {
        return std::unexpected(FrameResult::DeviceLost);
    }
    auto provoked = _impl->kernel->ProvokeDeviceLost();
    if (!provoked && provoked.error() == FrameResult::DeviceLost) {
        if (_impl->config.deviceLostPolicy == DeviceLostPolicy::Terminate) {
            EnterFatalDeviceLost(/*emitObservedChannel=*/true);
            return std::unexpected(FrameResult::DeviceLost);
        }
        // Same path a captured frame takes, so DeviceLostCount moves for the
        // reason production would, not because a test-only branch logged.
        kDeviceLostLog.Error("device lost; recreating the renderer");
        Render().DumpDeviceFaultReport();
        if (auto lostRes = HandleDeviceLost(); !lostRes) {
            EnterFatalDeviceLost(/*emitObservedChannel=*/false, lostRes.error());
            return std::unexpected(FrameResult::DeviceLost);
        }
        return {};
    }
    return provoked;
}

namespace {
auto ExecuteFrameRange(Engine& engine, const FramePlan& plan, size_t begin, size_t end, float dt, const FrameContext& ctx)
    -> std::expected<void, ErrorCode> {
    const auto steps = plan.Steps();
    for (size_t i = begin; i < end; ++i) {
        if (i >= steps.size()) {
            break;
        }
        if (const auto run = steps[i].run) {
            if (const auto step = run(engine, dt, ctx); !step) {
                return std::unexpected(step.error());
            }
        }
    }
    return {};
}
} // namespace

auto Engine::FramePending() const noexcept -> bool {
    return _impl->frameStage == EngineImpl::FrameStage::Ready;
}

auto Engine::AdvanceFrame(float dt) -> std::expected<void, ErrorCode> {
    using Stage = EngineImpl::FrameStage;
    if (SyncPendingDeviceLost())
        return std::unexpected(FrameResult::DeviceLost);
    if (_impl->frameStage != Stage::Idle)
        return std::unexpected(FramePipelineError::FrameInProgress);
    if (!std::isfinite(dt) || dt < 0.0f)
        return std::unexpected(FramePipelineError::InvalidDeltaTime);
    EnsureFramePlan();
    // Freeze the composition across both halves. Installation affects a later
    // frame; indices cannot drift while the host owns the staging interval.
    _impl->activeFramePlan = _impl->framePlan;
    const auto cleanup     = _impl->activeFramePlan.IndexOf("SceneCleanup");
    if (!cleanup)
        return std::unexpected(FrameError::StepFailed);
    _impl->frameBoundary = *cleanup + 1;
    _impl->frameStage    = Stage::Advancing;
    _impl->activeFrameDt = dt;
    _impl->kernel->InputFor().StepHaptics(dt);
    const FixedStepBatch batch = _impl->world->ConsumeFixedSteps(dt);
    _impl->activeFrameContext  = FrameContext {
        .fixedSteps = batch.steps,
        .alpha      = FrameAlpha {batch.alpha},
    };
    auto& bus = _impl->world->GetEventBus();
    bus.SetSwapBlocked(true);
    ZHLN::defer unlockSwap([&]() noexcept { bus.SetSwapBlocked(false); });
    auto& ctx = _impl->activeFrameContext;
    const auto executed = ExecuteFrameRange(*this, _impl->activeFramePlan, 0, _impl->frameBoundary, dt, ctx);
    if (!executed) {
        _impl->world->PoseUploads().Clear();
        _impl->frameStage = Stage::Idle;
        _impl->world->IncrementFrameCounter();
        if (SyncPendingDeviceLost())
            return std::unexpected(FrameResult::DeviceLost);
        return executed;
    }
    _impl->frameStage = Stage::Ready;
    return {};
}

auto Engine::FinishFrame() -> std::expected<void, ErrorCode> {
    using Stage = EngineImpl::FrameStage;
    // Check latched device loss before NoPendingFrame so a host exiting its
    // loop after a fatal loss can probe FinishFrame() without side effects
    // when no frame is pending (NoPendingFrame if healthy, DeviceLost if lost).
    if (SyncPendingDeviceLost()) {
        if (FramePending()) {
            _impl->world->PoseUploads().Clear();
            _impl->sceneData.Clear();
            Render().ClearImmediateDraws();
            _impl->frameStage = Stage::Idle;
            _impl->world->IncrementFrameCounter();
        }
        return std::unexpected(FrameResult::DeviceLost);
    }
    if (!FramePending())
        return std::unexpected(FramePipelineError::NoPendingFrame);
    _impl->frameStage = Stage::Rendering;
    auto& bus         = _impl->world->GetEventBus();
    bus.SetSwapBlocked(true);
    bool executedOk = false;
    ZHLN::defer unlockSwap([&]() noexcept {
        if (!executedOk || _impl->deviceLost.load(std::memory_order_acquire)) {
            _impl->world->PoseUploads().Clear();
        }
        _impl->sceneData.Clear();
        // Transient queues drain in the renderer's flush on the success path;
        // anything left (skipped/failed frame) must not leak into the next one.
        Render().ClearImmediateDraws();
        bus.SetSwapBlocked(false);
    });
    auto& ctx         = _impl->activeFrameContext;
    const auto executed =
        ExecuteFrameRange(*this, _impl->activeFramePlan, _impl->frameBoundary, _impl->activeFramePlan.Count(), _impl->activeFrameDt, ctx);
    executedOk        = executed.has_value();
    _impl->frameStage = Stage::Idle;
    _impl->world->IncrementFrameCounter();
    return executed;
}

auto Engine::CancelFrame() -> std::expected<void, ErrorCode> {
    using Stage = EngineImpl::FrameStage;
    if (!FramePending()) {
        (void)SyncPendingDeviceLost();
        return std::unexpected(FramePipelineError::NoPendingFrame);
    }
    // Simulation is consumed, but no image will be presented. Preserve the
    // last presented transform/camera history for the next rendered frame.
    _impl->world->PoseUploads().Clear(); // consumed simulation must not retain unpublished palettes
    _impl->sceneData.Clear();
    Render().ClearImmediateDraws();
    _impl->frameStage = Stage::Idle;
    _impl->world->IncrementFrameCounter();
    // If a frame-boundary call or ProvokeDeviceLost latched device loss under
    // Terminate before the host canceled the frame, finalize the fatal
    // transition here so the single DeviceLost line and window close still fire.
    (void)SyncPendingDeviceLost();
    return {};
}

auto Engine::Tick(float dt) -> std::expected<void, ErrorCode> {
    if (auto advanced = AdvanceFrame(dt); !advanced)
        return advanced;
    return FinishFrame();
}

auto Engine::Run(const EngineConfig& config, FrameCallback onFrame, ModuleInstaller installModules, EventPoller pollEvents) -> std::expected<void, ErrorCode> {
    Platform::Init();
    // Construct before the engine so its destructor (and any cleanup tasks)
    // finishes before the worker threads and fibers are retired.
    TaskSystem::Scope tasks;

    auto engine_res = Engine::Create(config);
    if (!engine_res) {
        return std::unexpected(engine_res.error());
    }

    auto engine = std::move(engine_res.value());
    engine->Session().FocusWindow();

    // The application's install pass: modules contribute components, declare
    // their frame steps, and mark the system graphs dirty for the first Tick.
    if (installModules != nullptr) {
        installModules(*engine);
    }

    Clock        runClock({.maxDeltaTime = 0.1f});

    while (engine->IsRunning()) {
        if (pollEvents != nullptr) {
            pollEvents(*engine);
        }
        engine->ProcessEvents();
        if (!engine->IsRunning()) {
            break;
        }

        const float rawDt = runClock.Tick();
        // The pacing clock only samples wall time; the simulation accumulator
        // belongs to Engine::Tick, so discard this unused one.
        runClock.ResetFixedAccumulator();

        // KernelSession/Engine already synchronized a resize during ProcessEvents.
        // Software FPS-cap sleeping belongs to the host loop (FramePacer); the
        // engine only honors display-paced delta time when reported.
        const std::optional<float> pacedDt = engine->Render().GetPacedDeltaTime();
        const float                tickDt  = pacedDt.value_or(rawDt);
        // Propagate the frame's real ErrorCode; Engine::Run has no richer
        // diagnosis of its own and must not flatten it to a generic one.
        if (onFrame) onFrame(*engine, tickDt);
        if (auto tick = engine->Tick(tickDt); !tick) {
            return std::unexpected(tick.error());
        }
    }

    if (engine->SyncPendingDeviceLost()) {
        return std::unexpected(FrameResult::DeviceLost);
    }
    return {};
}

} // namespace ZHLN

void ZHLN::Engine::PushKinematicPose(uint32_t jointOffset, std::span<const Mat4x4> modelJoints) {
    _impl->world->PushKinematicPose(jointOffset, modelJoints);
}
