// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Errors.hpp"

#include "Globals.hpp"
#include "Platform.hpp"
#include "TTY/Backend.hpp"
#include <Audio/Audio.hpp>
#include <Core/ErrorCode.hpp>
#include "KernelSession.hpp"
#include <Input/InputContext.hpp>
#include <Threading/TaskSystem.hpp>
#include <unordered_map>
#include <utility>
#include <Zahlen/Core/Platform.hpp>
#include <Core/EngineLog.hpp>
#include <cstdio>
#include <Render/Render.hpp>
#include <Window/PlatformHost.hpp>
#include <Window/Window.hpp>
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <new>
#include <vector>
#include "Render/Log.hpp"
#include <Render/Outcome.hpp>

namespace ZHLN {

namespace {

struct PrimaryReceiverTarget {
    InputContext*            input         = nullptr;
    std::optional<Extent2D>* pendingResize = nullptr;
};

struct WindowInputState {
    InputState     kbm {};
    UiCaptureState uiCapture {};
};

// The kernel is the host: it owns the on-disk pipeline binaries. The renderer
// only ever sees bytes in and bytes out, so all of this lives here.
auto MakePrimaryInputReceiver(PrimaryReceiverTarget& target) -> WindowInputReceiver {
    auto onKey = [](void* userdata, KeyCode key, bool pressed) -> void {
        static_cast<PrimaryReceiverTarget*>(userdata)->input->InjectKey(key, pressed);
    };

    auto onMouseMove = [](void* userdata, float x, float y) -> void {
        static_cast<PrimaryReceiverTarget*>(userdata)->input->InjectMouseMove(x, y);
    };

    auto onMouseRelative = [](void* userdata, float x, float y, float dx, float dy) -> void {
        static_cast<PrimaryReceiverTarget*>(userdata)->input->InjectMouseRelative(x, y, dx, dy);
    };

    auto onMouseScroll = [](void* userdata, float delta) -> void {
        static_cast<PrimaryReceiverTarget*>(userdata)->input->InjectMouseScroll(delta);
    };

    auto onResize = [](void* userdata, Extent2D extent) -> void {
        *static_cast<PrimaryReceiverTarget*>(userdata)->pendingResize = extent;
    };

    auto onChar = [](void* userdata, unsigned int codepoint) -> void {
        static_cast<PrimaryReceiverTarget*>(userdata)->input->InjectChar(codepoint);
    };

    auto onGamepadConnection = [](void* userdata, GamepadSlot slot, bool connected, std::string_view name) -> void {
        static_cast<PrimaryReceiverTarget*>(userdata)->input->InjectGamepadConnection(slot, connected, name);
    };

    auto onGamepadState = [](void* userdata, GamepadSlot slot, const GamepadHardwareSample& sample) -> void {
        static_cast<PrimaryReceiverTarget*>(userdata)->input->InjectGamepadSample(slot, sample);
    };

    return WindowInputReceiver {
        .userdata            = &target,
        .onKey               = onKey,
        .onMouseMove         = onMouseMove,
        .onMouseRelative     = onMouseRelative,
        .onMouseScroll       = onMouseScroll,
        .onResize            = onResize,
        .onChar              = onChar,
        .onGamepadConnection = onGamepadConnection,
        .onGamepadState      = onGamepadState,
    };
}

auto MakeSecondaryInputReceiver(WindowInputState& state) -> WindowInputReceiver {
    auto onKey = [](void* userdata, KeyCode key, bool pressed) -> void {
        if (key == KeyCode::Unknown) return;
        auto& kbm = static_cast<WindowInputState*>(userdata)->kbm;
        kbm.SetKey(key, pressed);
        if (pressed) kbm.QueueKeyPress(key);
    };

    auto onMouseMove = [](void* userdata, float x, float y) -> void {
        static_cast<WindowInputState*>(userdata)->kbm.ApplyLocalMotion(x, y);
    };

    auto onMouseRelative = [](void* userdata, float x, float y, float dx, float dy) -> void {
        static_cast<WindowInputState*>(userdata)->kbm.ApplyRelativeMotion(x, y, dx, dy);
    };

    auto onMouseScroll = [](void* userdata, float delta) -> void {
        static_cast<WindowInputState*>(userdata)->kbm.ApplyWheel(delta);
    };

    auto onChar = [](void* userdata, unsigned int codepoint) -> void {
        static_cast<WindowInputState*>(userdata)->kbm.QueueChar(codepoint);
    };

    return WindowInputReceiver {
        .userdata        = &state,
        .onKey           = onKey,
        .onMouseMove     = onMouseMove,
        .onMouseRelative = onMouseRelative,
        .onMouseScroll   = onMouseScroll,
        .onChar          = onChar,
    };
}

} // namespace

struct KernelSession::Impl {
    // Must stay first so workers are joined only after renderer/audio/hosts stop.
    TaskSystem::Scope                  tasks;
    ZHLN::LogSink                      ambientSink {};
    std::unique_ptr<Renderer::Context> renderContext;
    std::unique_ptr<AudioContext>            audioContext;

    PlatformHost            primaryHost;
    Extent2D                primaryExtent {}; // last size synchronized during ProcessEvents
    std::optional<Extent2D> pendingResize {};

    InputContext                                                    primaryInput;
    PrimaryReceiverTarget                                           primaryReceiverTarget {};
    std::unordered_map<WindowID, std::unique_ptr<WindowInputState>> secondaryInputs;
    std::vector<std::unique_ptr<Window>>                            secondaryWindows;
    // Window identities, primary first. Maintained on AddWindow/RemoveWindow and
    // once at Init, never rebuilt on read: a callback may be iterating it.
    std::vector<WindowID>               windowIDs {WindowID::Primary};

    EngineConfig config;
    ZHLN::LogSink previousSink {};
    // Own the bytes backing config.initialPipelineBinaryData across renderer
    // recreation.
    std::vector<uint8_t> pipelineBinaryData;
    bool                 glfwAcquired = false;
    uint64_t             nextWindowID = 2; // 1 is Primary

    // EngineConfig narrowed to what the renderer may see -- the same translation
    // AudioConfig gets a few lines below this struct. Config lives in
    // Render/Context.hpp, so the render layer never names EngineConfig.
    [[nodiscard]] auto MakeRendererConfig() const -> Renderer::Config {
        return Renderer::Config {
            .appName                   = config.appName,
            .vsync                     = config.vsync,
            .validationMode            = config.validationMode,
            .deviceLostPolicy          = config.deviceLostPolicy,
            .enableMeshShading         = config.enableMeshShading,
            .enablePipelineBinaries    = config.enablePipelineBinaries,
            .initialPipelineBinaryData = config.initialPipelineBinaryData,
            .crashDumpSink             = config.crashDumpSink,
            .crashDumpSinkUser         = config.crashDumpSinkUser,
        };
    }
};

auto KernelSession::Create(const EngineConfig& config, const ZHLN::LogSink ambientSink)
    -> std::expected<std::unique_ptr<KernelSession>, ErrorCode> {
    auto instance = std::unique_ptr<KernelSession>(new (std::nothrow) KernelSession());
    if (!instance) {
        return std::unexpected(KernelInitError::KernelAllocationFailed);
    }
    if (auto result = instance->InitInternal(config, ambientSink); !result) {
        return std::unexpected(result.error());
    }
    return instance;
}



auto KernelSession::InitInternal(const EngineConfig& cfg, const ZHLN::LogSink ambientSink) -> std::expected<void, ErrorCode> {
    _impl                    = std::make_unique<Impl>();
    _impl->ambientSink       = ambientSink;
    // Engine boundary: adapt the incoming logger into Core's ambient sink
    // once, here. From this point every thread in the process -- including
    // TaskSystem workers, which never pass through an install point --
    // logs through the engine's hub instead of the stderr default. The
    // previous Layer-0 sink is saved here and restored in ~KernelSession,
    // before this session's hub can be released by its owner.
    _impl->previousSink = ZHLN::GetLogSink();
    if (ambientSink.write != nullptr) {
        ZHLN::SetLogSink(ambientSink);
    }
    _impl->config                = cfg;
    _impl->primaryReceiverTarget = PrimaryReceiverTarget {
        .input         = &_impl->primaryInput,
        .pendingResize = &_impl->pendingResize,
    };
    const auto inputReceiver = MakePrimaryInputReceiver(_impl->primaryReceiverTarget);

    // Own caller-supplied bytes: the config's span must remain valid if a
    // device is recreated after the caller returns. Where those bytes come from
    // (a cache file, a resource archive, nowhere) is the host's business.
    _impl->pipelineBinaryData.assign(cfg.initialPipelineBinaryData.begin(), cfg.initialPipelineBinaryData.end());
    _impl->config.initialPipelineBinaryData = _impl->pipelineBinaryData;

    if (cfg.headless) {
        _impl->primaryHost = PlatformHost::CreateHeadless(cfg.width, cfg.height);
    } else if (!AcquireGlfw()) {
        if (!TTYBackend::IsSupported()) {
            return std::unexpected(KernelInitError::WindowCreationFailed);
        }
        Log("GLFW unavailable; falling back to a direct-to-display TTY session.");
        _impl->primaryHost = PlatformHost::CreateTTY(cfg.width, cfg.height, inputReceiver);
        if (!_impl->primaryHost.Valid()) {
            return std::unexpected(KernelInitError::TTYInitializationFailed);
        }
    } else {
        _impl->glfwAcquired = true;
        _impl->primaryHost  = PlatformHost::CreateWindowed(cfg.appName.data(), cfg.width, cfg.height, cfg.fullscreen, inputReceiver);
        if (!_impl->primaryHost.Valid()) {
            return std::unexpected(KernelInitError::WindowCreationFailed);
        }
    }

    InitRenderDocAPI();

    auto rc_res = Renderer::Context::Create(
        _impl->primaryHost.Target(), _impl->MakeRendererConfig(), Extent2D {.width = _impl->config.width, .height = _impl->config.height}
    );
    if (!rc_res) {
        return std::unexpected(rc_res.error());
    }
    _impl->renderContext = std::move(rc_res.value());
    _impl->primaryExtent = _impl->primaryHost.GetSize();
    // AudioContext logs its device init through the ambient logger
    // installed above -- no second, redundant scope needed.
    _impl->audioContext = std::make_unique<AudioContext>(AudioConfig {.headless = cfg.headless});

    // The engine owns no store: the host keeps its provider, its mounts and
    // its importer registry. Nothing here
    // probes for a pak or mounts anything.
    return {};
}

KernelSession::~KernelSession() {
    // Restore the Layer-0 sink that predates this session first: after
    // this point the session's hub may be released by its owner, and no
    // teardown line may be routed into it (or left pointing at it).
    ZHLN::SetLogSink(_impl ? _impl->previousSink : ZHLN::LogSink {});
    if (_impl == nullptr) {
        return;
    }


    // Nothing to persist here: the binaries are a cache, not an event, so the
    // host pulls them from Graphics()->PipelineBinaryData() before it drops the
    // engine, and Destroy() stays free of storage policy.
    _impl->renderContext.reset();
    _impl->audioContext.reset();
    _impl->secondaryWindows.clear();
    _impl->primaryHost = PlatformHost();

    if (_impl->glfwAcquired) {
        ReleaseGlfw();
    }
}

auto KernelSession::IsRunning() const -> bool {
    return _impl->primaryHost.IsRunning();
}

auto KernelSession::GetPlatformHost() noexcept -> PlatformHost& {
    return _impl->primaryHost;
}

auto KernelSession::GetPlatformHost() const noexcept -> const PlatformHost& {
    return _impl->primaryHost;
}

auto KernelSession::GetWindow() noexcept -> ZHLN::Optional<Window&> {
    return _impl->primaryHost.AsWindow();
}

void KernelSession::ProcessEvents() {
    _impl->primaryHost.PollEvents();

    // The primary presentation target reports the actual framebuffer extent.
    // Synchronize at event-poll time, before the engine begins its frame. A headless caller's SetResolution is still valid:
    // its target size changes here only when the caller changed it explicitly.
    const Extent2D size = _impl->primaryHost.GetSize();
    if (size.width != _impl->primaryExtent.width || size.height != _impl->primaryExtent.height) {
        _impl->primaryExtent = size;
        if (_impl->renderContext && !_impl->renderContext->IsLost()) {
            _impl->renderContext->SetResolution(size);
        }
    }

    if (_impl->primaryHost.WantsQuitProcess()) {
        _impl->primaryHost.AcknowledgeQuitProcess();
        _impl->primaryHost.Close();
        return;
    }

    for (const auto& window: _impl->secondaryWindows) {
        if (window != nullptr && window->WantsQuitProcess()) {
            window->AcknowledgeQuitProcess();
            _impl->primaryHost.Close();
            break;
        }
    }
}

auto KernelSession::AddWindow(const String32& title, uint32_t width, uint32_t height, bool fullscreen) -> WindowID {
    if (!_impl->primaryHost.Valid() || !_impl->primaryHost.AsWindow() || !_impl->glfwAcquired ||
        _impl->nextWindowID == 0) return {};
    const WindowID id {_impl->nextWindowID++};
    auto           input = std::make_unique<WindowInputState>();
    input->kbm.seat      = kPrimarySeat;
    auto window = std::make_unique<Window>(title, width, height, fullscreen, MakeSecondaryInputReceiver(*input), id);
    if (window->GetNativeHandle() == nullptr) return {};
    _impl->secondaryInputs.emplace(id, std::move(input));
    _impl->secondaryWindows.push_back(std::move(window));
    _impl->windowIDs.push_back(id);
    return id;
}

void KernelSession::RemoveWindow(WindowID id) {
    if (id == WindowID::Primary) return;
    auto* window = WindowFor(id);
    if (window == nullptr) return;
    if (_impl->renderContext && *_impl->renderContext) {
        // A removed window has no frame to fail and no recovery to attach to, so a
        // failed release is reported here as the teardown fact it is -- the same
        // treatment Context::Destroy() gives one -- and deliberately not
        // counted, because nothing recovered from it. API is void, so this is the
        // only channel it has.
        const bool alreadyLost = _impl->renderContext->IsLost();
        if (const auto released = _impl->renderContext->ReleaseTarget(_impl->primaryHost.TargetFor(*window)); !released) {
            if (released.error() == FrameResult::DeviceLost) {
                if (!alreadyLost) {
                    kLog.Error("GPU device lost while releasing a removed window's target ({}).", released.error());
                }
            } else {
                Renderer::kRenderLog.Warn("Failed to release a removed window's target ({}).", released.error());
            }
        }
    }
    // Save identity before destroying the window; never read through a freed reference.
    std::erase_if(_impl->secondaryWindows, [window](const auto& owned) { return owned.get() == window; });
    _impl->secondaryInputs.erase(id);
    std::erase(_impl->windowIDs, id);
}

void KernelSession::BeginInputFrame() {
    _impl->primaryInput.BeginFrame();
    for (auto& [id, input]: _impl->secondaryInputs) input->kbm.BeginFrame();
}

auto KernelSession::InputFor() noexcept -> InputContext& {
    return _impl->primaryInput;
}

auto KernelSession::WindowKeyboardMouse(WindowID id) const noexcept -> const InputState& {
    if (id == WindowID::Primary) return _impl->primaryInput.SeatKeyboardMouse(kPrimarySeat);
    if (const auto it = _impl->secondaryInputs.find(id); it != _impl->secondaryInputs.end()) return it->second->kbm;
    static const InputState kEmpty {};
    return kEmpty;
}

auto KernelSession::ConsumeWindowInput(WindowID id) noexcept -> InputState {
    if (id == WindowID::Primary) return _impl->primaryInput.ConsumePhysicalInput(kPrimarySeat);
    if (const auto it = _impl->secondaryInputs.find(id); it != _impl->secondaryInputs.end()) {
        auto snapshot = it->second->kbm;
        it->second->kbm.ClearQueuedInput();
        return snapshot;
    }
    return InputState {};
}

void KernelSession::SyncWindowCaptureFlags(WindowID id, bool wantCaptureKeyboard, bool wantCaptureMouse) noexcept {
    if (id == WindowID::Primary) {
        _impl->primaryInput.SyncCaptureFlags(wantCaptureKeyboard, wantCaptureMouse, kPrimarySeat);
        return;
    }
    if (const auto it = _impl->secondaryInputs.find(id); it != _impl->secondaryInputs.end()) {
        it->second->uiCapture = UiCaptureState {.keyboard = wantCaptureKeyboard, .mouse = wantCaptureMouse};
    }
}

auto KernelSession::ConsumePendingResize() noexcept -> std::optional<Extent2D> {
    return std::exchange(_impl->pendingResize, std::nullopt);
}

auto KernelSession::HasPendingResize() const noexcept -> bool {
    return _impl->pendingResize.has_value();
}

auto KernelSession::WindowIDs() const noexcept -> std::span<const WindowID> {
    return _impl->windowIDs;
}

auto KernelSession::WindowFor(WindowID id) const noexcept -> Window* {
    if (id == WindowID::Primary) {
        // Null in a headless or TTY session: there is a primary target but no
        // Window to go with it.
        const auto primary = _impl->primaryHost.AsWindow();
        return primary ? &*primary : nullptr;
    }
    for (const auto& owned: _impl->secondaryWindows) {
        auto* window = owned.get();
        if (window != nullptr && window->ID() == id) {
            return window;
        }
    }
    return nullptr;
}

auto KernelSession::WindowRunning(WindowID id) const noexcept -> bool {
    if (id == WindowID::Primary) return IsRunning();
    const auto* window = WindowFor(id);
    return window != nullptr && window->IsRunning();
}
auto KernelSession::WindowExtent(WindowID id) const noexcept -> Extent2D {
    if (id == WindowID::Primary) return GetPlatformHost().GetSize();
    const auto* window = WindowFor(id);
    return window != nullptr ? window->GetSize() : Extent2D {};
}
auto KernelSession::WindowPresent(WindowID id) const noexcept -> bool {
    return WindowFor(id) != nullptr;
}
auto KernelSession::WindowCustomCursor(WindowID id) const noexcept -> bool {
    if (id == WindowID::Primary) return GetPlatformHost().UsesCustomCursor();
    const auto* window = WindowFor(id);
    return window != nullptr && window->UsesCustomCursor();
}
auto KernelSession::WindowCursorMode(WindowID id) const noexcept -> CursorMode {
    if (id == WindowID::Primary) return GetPlatformHost().GetCursorMode();
    const auto* window = WindowFor(id);
    return window != nullptr ? window->GetCursorMode() : CursorMode::System;
}
auto KernelSession::WindowMouseCaptured(WindowID id) const noexcept -> bool {
    if (id == WindowID::Primary) return GetPlatformHost().IsMouseCaptured();
    const auto* window = WindowFor(id);
    return window != nullptr && window->IsMouseCaptured();
}
auto KernelSession::WindowFocused(WindowID id) const noexcept -> bool {
    if (id == WindowID::Primary) return GetPlatformHost().IsFocused();
    const auto* window = WindowFor(id);
    return window != nullptr && window->IsFocused();
}
void KernelSession::SetWindowCursorMode(WindowID id, CursorMode mode) noexcept {
    if (id == WindowID::Primary) { GetPlatformHost().SetCursorMode(mode); return; }
    if (auto* window = WindowFor(id)) window->SetCursorMode(mode);
}
void KernelSession::CaptureWindowMouse(WindowID id, bool captured) noexcept {
    if (id == WindowID::Primary) { GetPlatformHost().CaptureMouse(captured); return; }
    if (auto* window = WindowFor(id)) window->CaptureMouse(captured);
}
void KernelSession::FocusWindow(WindowID id) noexcept {
    if (id == WindowID::Primary) { GetPlatformHost().Focus(); return; }
    if (auto* window = WindowFor(id)) window->Focus();
}
void KernelSession::CloseWindow(WindowID id) const noexcept {
    if (id == WindowID::Primary) { const_cast<KernelSession*>(this)->GetPlatformHost().Close(); return; }
    if (auto* window = WindowFor(id)) window->Close();
}
void KernelSession::SetWindowFileDropHandler(WindowID id, void (*handler)(void*, const FileDrop*, uint32_t), void* userdata) noexcept {
    if (id == WindowID::Primary) { GetPlatformHost().SetFileDropHandler(handler, userdata); return; }
    if (auto* window = WindowFor(id)) window->SetFileDropHandler(handler, userdata);
}
auto KernelSession::Clipboard() const -> std::string {
    return GetPlatformHost().GetClipboardText();
}
void KernelSession::SetClipboard(std::string_view text) {
    GetPlatformHost().SetClipboardText(text);
}

auto KernelSession::AcquireTarget(WindowID id) noexcept -> Renderer::FrameOutcome<FrameTarget> {
    if (id == WindowID::Primary) return _impl->renderContext->AcquireTarget(_impl->primaryHost.Target());
    auto* window = WindowFor(id);
    if (window == nullptr) return std::optional<FrameTarget> {};
    return _impl->renderContext->AcquireTarget(_impl->primaryHost.TargetFor(*window));
}

auto KernelSession::GetAcquiredTarget(WindowID id) noexcept -> std::optional<FrameTarget> {
    if (id == WindowID::Primary) return _impl->renderContext->GetAcquiredTarget(_impl->primaryHost.Target());
    auto* window = WindowFor(id);
    if (window == nullptr) return std::nullopt;
    return _impl->renderContext->GetAcquiredTarget(_impl->primaryHost.TargetFor(*window));
}

auto KernelSession::HasRenderContext() const noexcept -> bool {
    return _impl != nullptr && _impl->renderContext != nullptr && *_impl->renderContext;
}
auto KernelSession::GetRenderContext() -> Renderer::Context& {
    return *_impl->renderContext;
}
auto KernelSession::GetAudioContext() -> AudioContext& {
    return *_impl->audioContext;
}
auto KernelSession::GetConfig() const noexcept -> const EngineConfig& {
    return _impl->config;
}

auto KernelSession::HandleDeviceLost(const bool drainDevice) noexcept -> std::expected<void, ErrorCode> {
    if (!_impl->renderContext || !*_impl->renderContext) {
        // Recovery can be entered with nothing to recover -- no renderer at all, or
        // one whose Destroy() has already taken the implementation: say so instead
        // of dereferencing either.
        return std::unexpected(RenderSystemError::RenderContextUnavailable);
    }
    // Pure recovery: nothing is logged or counted here. This is also the path a
    // deliberate reset takes (IEngine::RecreateGraphicsDevice), and a reset is not a
    // loss. The loss line is emitted where a loss is observed -- Engine::Present and
    // Engine::ProvokeDeviceLost.
    // Transfer every live virtualized GPU resource (buffers, BLAS specs,
    // 2D/cube/render textures, materials, morph delta and joint palettes,
    // graphics settings, custom viewport, and environment radiance) across
    // Context recreation so all caller-held IDs stay valid unchanged.
    const bool     shouldDrain = drainDevice && !_impl->renderContext->IsLost();
    const Extent2D savedExtent = _impl->renderContext->GetFramebufferSize().value_or(
        Extent2D {.width = _impl->config.width, .height = _impl->config.height}
    );
    auto virtualResources = _impl->renderContext->ExtractVirtualResources();
    // Nothing is logged here either way: the observer that saw the loss wrote the
    // line -- and took the fault report. What differs is the drain. A recovery is
    // running *because* the device is gone, so it releases without a WaitIdle; a
    // caller resetting a healthy device (IEngine::RecreateGraphicsDevice) has GPU
    // work in flight and must drain before the swapchain, semaphores, command
    // pools and buffers it is about to destroy stop being referenced by pending
    // submissions. Destroy() is that path: WaitIdle, dump a fault report if the
    // drain itself finds a loss, then release. Either way the context is released
    // exactly once, and the destructor's Destroy() finds !_impl and does nothing.
    // Keep the released Context wrapper in place until Create/Adopt succeed
    // (its backend device and Impl are already released above) so RenderServices
    // and GetRenderContext() never dangle if replacement fails.
    if (shouldDrain) {
        _impl->renderContext->Destroy();
    } else {
        _impl->renderContext->ReleaseDevice(/*drainDevice=*/false);
    }

    auto rc_res = Renderer::Context::Create(
        _impl->primaryHost.Target(), _impl->MakeRendererConfig(), savedExtent
    );
    if (!rc_res) {
        _impl->renderContext->MarkDeviceLost();
        return std::unexpected(rc_res.error());
    }
    if (auto adopted = rc_res.value()->AdoptVirtualResources(std::move(virtualResources)); !adopted) {
        rc_res.value()->ReleaseDevice(/*drainDevice=*/false);
        _impl->renderContext->MarkDeviceLost();
        return std::unexpected(adopted.error());
    }
    _impl->renderContext = std::move(rc_res.value());
    return {};
}

auto KernelSession::ProvokeDeviceLost() -> std::expected<void, ErrorCode> {
    if (!_impl->renderContext || !*_impl->renderContext) {
        return std::unexpected(RenderSystemError::RenderContextUnavailable);
    }
    return _impl->renderContext->ProvokeDeviceLost();
}

} // namespace ZHLN
