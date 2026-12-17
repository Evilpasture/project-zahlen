#include "ArticulationContext.hpp"
#include "EngineErrors.hpp"
// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ArticulationContext.hpp"
#include "CullingSystem.hpp"
#include "EngineGlobals.hpp"
#include "Hierarchy.hpp"
#include "InputContext.hpp"
#include "KernelSession.hpp"
#include "Platform.hpp"
#include "PrimaryCamera.hpp"
#include "RenderSystem.hpp"
#include "SceneCleanupSystem.hpp"
#include "SystemWiring.hpp"
#include <audio/Audio.hpp>
#include <Zahlen/COM/FrameTypes.hpp>
#include <Zahlen/Core/COM/Ref.hpp>
#include <core/Arena.hpp>
#include <Zahlen/Core/Diagnostics.hpp>
#include <Zahlen/Core/HashMap.hpp>
#include <core/Trace.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <core/ErrorCode.hpp>
#include <ecs/ECS.hpp>
#include <ecs/EntityCommandBuffer.hpp>
#include <ecs/EventBus.hpp>
#include <ecs/SystemGraph.hpp>
#include <Zahlen/Engine/Clock.hpp>
#include <engine/Engine.hpp>
#include <engine/Frame.hpp>
#include <engine/FramePlan.hpp>
#include <engine/PoseUploads.hpp>
#include <engine/CameraHistory.hpp>
#include <engine/VisibilityState.hpp>
#include <engine/World.hpp>
#include <Zahlen/Input/Input.hpp>
#include <Zahlen/Log.hpp>
#include <Zahlen/Math/Camera.hpp>
#include <physics/Physics.hpp>
#include <render/Render.hpp>
#include <Zahlen/Threading/TaskSystem.hpp>
#include <threading/Thread.hpp>
#include <window/PlatformHost.hpp>
#include <window/Window.hpp>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <optional>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>
#include "engine/EngineLog.hpp"
#include <render/RenderOutcome.hpp>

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

    Engine::PhysicsSubstepHooks                physicsSubstepHooks;
    ECS::ExtensionServices                     extensions;
    std::vector<Engine::SceneCleanupPass>      sceneCleanupPasses;
    std::vector<Engine::EntityCleanupListener> entityCleanupListeners;

    // The simulation clock owns the fixed-step accumulator. Engine::Tick feeds
    // it once per frame and drains it with ConsumeFixedSteps; no mutable alpha
    // or accumulator is stored on the engine any more.
    Clock frameClock;

    enum class FrameStage { Idle, Advancing, Ready, Rendering };
    FrameStage   frameStage = FrameStage::Idle;
    FramePlan    activeFramePlan;
    FrameContext activeFrameContext;
    float        activeFrameDt = 0;
    size_t       frameBoundary = 0;

    // Created on the first frame that asks for a system context, because that is
    // the first moment the task system's worker count is known and is also
    // before any graph dispatch. Sized for the whole app run; ResetWorkerScratch
    // is what the frame loop does with it.
    std::unique_ptr<WorkerScratchPool> workerScratch;

    // The engine's services, bound once (they are references), and the two
    // typed graphs built with them. Created during InitInternal once the
    // world and kernel exist; graph getters never initialize or rebuild them.
    // The simulation -> renderer channel for skinning poses. Engine-owned, so
    // both graphs reach the same queue through services.
    PoseUploadQueue     poseUploads;
    Renderer::SceneData sceneData;

    std::unique_ptr<SimServices>    simServices;
    std::unique_ptr<RenderServices> renderServices;
    std::unique_ptr<SimGraph>       prePhysicsGraph;
    std::unique_ptr<SimGraph>       fixedStepGraph;
    std::unique_ptr<SimGraph>       updateGraph;
    std::unique_ptr<RenderGraph>    renderGraph;

    void*        gameState    = nullptr;
    uint64_t     frameCounter = 0;
    // Read by the pacing loop in Run() on every iteration; settable at any
    // time, which is why it is state here rather than a field of config.
    uint32_t          maxFramesPerSecond = 0;
    std::atomic<bool> deviceLost {false};
    std::atomic_flag  fatalLossLogged {};
    String64          cachedRendererName {};
    String256         cachedGpuName {};
    EngineConfig      config;
};

void Engine::SetMaxFramesPerSecond(uint32_t fps) noexcept {
    _impl->maxFramesPerSecond = fps;
}

auto Engine::MaxFramesPerSecond() const noexcept -> uint32_t {
    return _impl->maxFramesPerSecond;
}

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
        const auto* frame = _impl->world->CameraHistoryForServices().Find(primary->entity);
        f.Update(frozen || frame == nullptr ? _impl->world->FrozenViewProj() : frame->viewProj);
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
            .extensions    = _impl->extensions,
            .cullingStats  = _impl->world->GetCullingStats(),
            .visibility    = _impl->world->VisibilityForServices(),
            .cameraHistory = _impl->world->CameraHistoryForServices(),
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
    _impl->config   = cfg;
    // Seeded once here; from now on the engine's own value is authoritative
    // and EngineConfig is never consulted for pacing again.
    _impl->maxFramesPerSecond = cfg.fpsLimit;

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

    _impl->prePhysicsGraph.reset();
    _impl->fixedStepGraph.reset();
    _impl->updateGraph.reset();
    _impl->renderGraph.reset();
    _impl->extensions.Clear();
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
    input.RefreshActionsForCurrentFrame(&_impl->world->GetEventBus());
}

void Engine::SynchronizeResize() {
    if (_impl->deviceLost.load(std::memory_order_acquire)) {
        (void)_impl->kernel->InputFor().ConsumePendingResize();
        return;
    }
    const auto resized = _impl->kernel->InputFor().ConsumePendingResize();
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

void Engine::PollLateInput() {
    _impl->kernel->ProcessEvents();
    SynchronizeResize();
    _impl->kernel->InputFor().RefreshActionsForCurrentFrame(&_impl->world->GetEventBus());
}

auto Engine::GetCurrentFrame() const noexcept -> uint64_t {
    return _impl->frameCounter;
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
auto Engine::Render() noexcept -> Renderer::RenderContext& { return _impl->kernel->GetRenderContext(); }
auto Engine::Render() const noexcept -> const Renderer::RenderContext& { return _impl->kernel->GetRenderContext(); }
auto Engine::Physics() noexcept -> PhysicsContext& { return _impl->world->GetPhysics(); }
auto Engine::Physics() const noexcept -> const PhysicsContext& { return _impl->world->GetPhysics(); }
auto Engine::Audio() noexcept -> AudioContext& { return _impl->kernel->GetAudioContext(); }
auto Engine::Audio() const noexcept -> const AudioContext& { return _impl->kernel->GetAudioContext(); }
auto Engine::Scene() noexcept -> Renderer::SceneData& { return _impl->sceneData; }
auto Engine::Scene() const noexcept -> const Renderer::SceneData& { return _impl->sceneData; }
auto Engine::Registry() noexcept -> ECS::Registry& { return _impl->world->GetRegistry(); }
auto Engine::Registry() const noexcept -> const ECS::Registry& { return _impl->world->GetRegistry(); }
auto Engine::Input(WindowID window) noexcept -> InputContext& { return _impl->kernel->InputFor(window); }
auto Engine::Input(WindowID window) const noexcept -> const InputContext& { return _impl->kernel->InputFor(window); }

auto Engine::CullingStatsSnapshot() const noexcept -> CullingStats {
    return _impl->world->GetCullingStats();
}
void Engine::ResetCullingStats() noexcept {
    _impl->world->GetCullingStats() = {};
}
void Engine::SetCullingEnabled(bool enabled) noexcept {
    _impl->world->GetCullingStats().EnableCulling = enabled;
}
void Engine::SetFreezeFrustum(bool freeze) noexcept {
    _impl->world->GetCullingStats().FreezeFrustum = freeze;
}
auto Engine::PhysicsDrawMode() const noexcept -> int {
    return _impl->world->PhysicsDrawMode();
}
void Engine::SetPhysicsDrawMode(int mode) noexcept {
    _impl->world->SetPhysicsDrawMode(mode);
}
auto Engine::Configuration() const noexcept -> const EngineConfig& {
    return _impl->kernel->GetConfig();
}

auto Engine::EvaluateInput(Engine& engine, float, const FrameContext&) -> std::expected<void, ErrorCode> {
    auto& bus = engine._impl->world->GetEventBus();
    engine._impl->kernel->InputFor().RefreshActionsForCurrentFrame(&bus);
    // Promote pending events (previous frame + inter-frame + same-frame input
    // hotplug events) into the committed read buffer before physics / graphs.
    bus.SwapBuffersForFrame();
    return {};
}

auto Engine::Present(Engine& engine, float dt, const FrameContext&) -> std::expected<void, ErrorCode> {
    if (engine.SyncPendingDeviceLost()) {
        return std::unexpected(FrameResult::DeviceLost);
    }
    auto renderRes = RenderSystem::Update(engine, engine.Registry(), engine._impl->sceneData, engine._impl->poseUploads, dt);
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
// Per-worker scratch. A system's SoAScratch allocation is capped by this, so it
// is the number to raise when a system reports that its scratch does not fit --
// one arena per worker, so the process total is this times the worker count.
constexpr size_t kWorkerScratchBytes = 256 * 1024;
} // namespace

void Engine::InitializeSystemGraphs() {
    auto& render = _impl->kernel->GetRenderContext();

    _impl->simServices = std::make_unique<SimServices>(SimServices {
        .physics      = _impl->world->GetPhysics(),
        .audio        = _impl->kernel->GetAudioContext(),
        .input        = _impl->kernel->InputFor(),
        .articulation = _impl->world->GetArticulationContext(),
        .events       = _impl->world->GetEventBus(),
        .extensions   = _impl->extensions,
        .poseUploads  = _impl->poseUploads,
    });

    _impl->renderServices = std::make_unique<RenderServices>(RenderServices {
        .render        = render,
        .scene         = _impl->sceneData,
        .input         = _impl->kernel->InputFor(),
        .extensions    = _impl->extensions,
        .cullingStats  = _impl->world->GetCullingStats(),
        .visibility    = _impl->world->VisibilityForServices(),
        .cameraHistory = _impl->world->CameraHistoryForServices(),
    });

    _impl->prePhysicsGraph   = std::make_unique<SimGraph>(_impl->world->GetRegistry(), *_impl->simServices, &MarkPendingDestroy);
    _impl->fixedStepGraph    = std::make_unique<SimGraph>(_impl->world->GetRegistry(), *_impl->simServices, &MarkPendingDestroy);
    _impl->updateGraph       = std::make_unique<SimGraph>(_impl->world->GetRegistry(), *_impl->simServices, &MarkPendingDestroy);
    _impl->renderGraph       = std::make_unique<RenderGraph>(_impl->world->GetRegistry(), *_impl->renderServices, &MarkPendingDestroy);
    BuildSystemGraphs(*this);
}

auto Engine::MakeFrame(float dt, FrameAlpha alpha) -> Frame {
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

void Engine::ResetWorkerScratch() noexcept {
    if (_impl->workerScratch != nullptr) {
        _impl->workerScratch->ResetAll();
    }
}


auto Engine::GetPrePhysicsGraph() -> SimGraph& {
    return *_impl->prePhysicsGraph;
}

auto Engine::GetFixedStepGraph() -> SimGraph& {
    return *_impl->fixedStepGraph;
}

auto Engine::GetUpdateGraph() -> SimGraph& {
    return *_impl->updateGraph;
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
    SceneCleanupSystem::ProcessPending(*this, Registry());
}

void Engine::ReleaseSceneContents() {
    SceneCleanupSystem::ClearAll(*this, Registry());
    _impl->poseUploads.Clear();
    _impl->sceneData.Clear();
    // Queued destroys and any surviving bodies retain their own shapes.
    Physics().ClearMeshShapeCache();
    ClearVisibilityLists();
    _impl->world->GetEventBus().ClearEvents();
    ResetCullingStats();
    SetPhysicsDrawMode(0);
    if (_impl->prePhysicsGraph != nullptr) {
        _impl->prePhysicsGraph->ResetLocals();
    }
    if (_impl->fixedStepGraph != nullptr) {
        _impl->fixedStepGraph->ResetLocals();
    }
    if (_impl->updateGraph != nullptr) {
        _impl->updateGraph->ResetLocals();
    }
    if (_impl->renderGraph != nullptr) {
        _impl->renderGraph->ResetLocals();
    }
}

void Engine::ClearScene() {
    // A replacement between stages invalidates this frame's visibility/history
    // inputs. Consume its simulation once, without rendering the replacement.
    if (FramePending())
        (void) CancelFrame();
    _impl->world->CameraHistoryForServices().Clear();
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
    if (listener) {
        _impl->entityCleanupListeners.push_back(std::move(listener));
    }
}

void Engine::RunSceneCleanupPasses(std::span<const Entity> pendingDestroy, bool all) {
    for (const auto pass: _impl->sceneCleanupPasses) {
        pass(*this, all);
    }
    const auto listeners = _impl->entityCleanupListeners;
    for (const auto& listener: listeners) {
        listener(pendingDestroy, all);
    }
}

void Engine::ClearVisibilityLists() noexcept {
    _impl->world->VisibilityForServices().Clear();
}

auto Engine::GetVisibleEntities() const noexcept -> std::span<const Entity> {
    return _impl->world->GetVisibleEntities();
}
auto Engine::GetVisibleShadowEntities() const noexcept -> std::span<const Entity> {
    return _impl->world->GetVisibleShadowEntities();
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
    return _impl->extensions;
}

auto Engine::Services() const noexcept -> const ECS::ExtensionServices& {
    return _impl->extensions;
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
    _impl->frameClock.Advance(static_cast<double>(dt));
    const FixedStepBatch batch = _impl->frameClock.ConsumeFixedSteps(kFixedStepDt, kMaxFixedSteps);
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
        _impl->poseUploads.Clear();
        _impl->frameStage = Stage::Idle;
        ++_impl->frameCounter;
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
            _impl->poseUploads.Clear();
            _impl->sceneData.Clear();
            _impl->frameStage = Stage::Idle;
            ++_impl->frameCounter;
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
            _impl->poseUploads.Clear();
        }
        _impl->sceneData.Clear();
        bus.SetSwapBlocked(false);
    });
    auto& ctx         = _impl->activeFrameContext;
    const auto executed =
        ExecuteFrameRange(*this, _impl->activeFramePlan, _impl->frameBoundary, _impl->activeFramePlan.Count(), _impl->activeFrameDt, ctx);
    executedOk        = executed.has_value();
    _impl->frameStage = Stage::Idle;
    ++_impl->frameCounter;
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
    _impl->poseUploads.Clear(); // consumed simulation must not retain unpublished palettes
    _impl->sceneData.Clear();
    _impl->frameStage = Stage::Idle;
    ++_impl->frameCounter;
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
        const auto frameStart = Clock::SteadyClock::now();
        if (pollEvents != nullptr) {
            pollEvents(*engine);
        }
        engine->ProcessEvents();
        if (!engine->IsRunning()) {
            break;
        }

        // Re-read per frame: this is a load from EngineImpl, not a config
        // lookup, and it lets SetMaxFramesPerSecond take effect mid-run.
        const uint32_t maxFramesPerSecond = engine->MaxFramesPerSecond();
        const double   targetFrameTime =
            maxFramesPerSecond > 0 ? 1.0 / static_cast<double>(maxFramesPerSecond) : 0.0;

        const float rawDt = runClock.Tick();
        // The pacing clock only samples wall time; the simulation accumulator
        // belongs to Engine::Tick, so discard this unused one.
        runClock.ResetFixedAccumulator();

        // KernelSession/Engine already synchronized a resize during ProcessEvents.
        constexpr double           kFpsCapSlack = 1.05;
        const std::optional<float> pacedDt      = engine->Render().GetPacedDeltaTime();
        const bool  displayPaced = pacedDt.has_value() && (maxFramesPerSecond == 0 || targetFrameTime <= static_cast<double>(*pacedDt) * kFpsCapSlack);
        const float tickDt       = displayPaced ? *pacedDt : rawDt;
        // Propagate the frame's real ErrorCode; Engine::Run has no richer
        // diagnosis of its own and must not flatten it to a generic one.
        if (onFrame) onFrame(*engine, tickDt);
        if (auto tick = engine->Tick(tickDt); !tick) {
            return std::unexpected(tick.error());
        }

        if (maxFramesPerSecond > 0 && !displayPaced) {
            auto   now          = Clock::SteadyClock::now();
            double frameElapsed = std::chrono::duration<double>(now - frameStart).count();
            if (frameElapsed < targetFrameTime) {
                double sleepTime = targetFrameTime - frameElapsed;
                if (sleepTime > 0.002) {
                    std::this_thread::sleep_for(std::chrono::microseconds(static_cast<int64_t>((sleepTime - 0.001) * 1e6)));
                }
                while (std::chrono::duration<double>(Clock::SteadyClock::now() - frameStart).count() < targetFrameTime) {
                    CPURelax();
                }
            }
        }
    }

    if (engine->SyncPendingDeviceLost()) {
        return std::unexpected(FrameResult::DeviceLost);
    }
    return {};
}

} // namespace ZHLN

void ZHLN::Engine::PushKinematicPose(uint32_t jointOffset, std::span<const Mat4x4> modelJoints) {
    _impl->poseUploads.PushKinematic(jointOffset, modelJoints);
}
