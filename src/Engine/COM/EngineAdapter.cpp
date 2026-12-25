// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Engine.hpp"
#include "TaskSystemAdapter.hpp"

#include <Audio/Audio.hpp>
#include <Core/Profiler.hpp>
#include <Engine/Log.hpp>
#include <Engine/KernelSession.hpp>
#include <Zahlen/Input/Input.hpp>
#include <Render/Context.hpp>
#include <Window/PlatformHost.hpp>
#include <Window/Window.hpp>
#include <Zahlen/COM/IProfiler.hpp>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <new>
#include <span>
#include <string_view>
#include <vector>

namespace ZHLN::COM {

namespace {

class ProfilerAdapter final: public Implements<ProfilerAdapter, IProfiler> {
  public:
    void IterateMetrics(MetricCallback callback, void* userData) const noexcept override {
        if (callback == nullptr) {
            return;
        }
        struct Bridge {
            MetricCallback fn;
            void*          user;
        } bridge {callback, userData};
        CPUProfiler::IterateMetrics(
            [](const char* name, float cpuTimeMS, float rollingAverageMS, const float* history, size_t historyCount, uint64_t sampleCount,
               void* rawBridge) {
                const auto* b = static_cast<const Bridge*>(rawBridge);
                b->fn(
                    StringView(name != nullptr ? name : ""),
                    cpuTimeMS,
                    rollingAverageMS,
                    Span<const float>(history, historyCount),
                    sampleCount,
                    b->user
                );
            },
            &bridge
        );
    }
};

} // namespace

bool Engine::LendsInterface(const InterfaceID id) const noexcept {
    if (id == InterfaceIdOf<IWindowHost>()) {
        return !Session().GetConfig().headless;
    }
    if (id == InterfaceIdOf<IAudioDevice>() || id == InterfaceIdOf<IAudioPost>()) {
        return Sound().IsInitialized();
    }
    return true;
}

void* Engine::QueryInterface(InterfaceID id) noexcept {
    if (!LendsInterface(id)) return nullptr;
    if (id == InterfaceIdOf<ILogger>() && m_logger) {
        m_logger->AddRef();
        return m_logger.Get();
    }
    if (id == InterfaceIdOf<IProfiler>() && m_profiler) {
        m_profiler->AddRef();
        return m_profiler.Get();
    }
    if (id == InterfaceIdOf<ITaskSystem>() && m_tasks) {
        m_tasks->AddRef();
        return m_tasks.Get();
    }
    if (id == InterfaceIdOf<IServiceRegistry>() && m_services) {
        m_services->AddRef();
        return m_services.Get();
    }
    if (id == InterfaceIdOf<IEventBus>() && m_events) {
        m_events->AddRef();
        return static_cast<IEventBus*>(m_events.Get());
    }
    if (id == InterfaceIdOf<ISystemScheduler>() && m_scheduler) {
        m_scheduler->AddRef();
        return static_cast<ISystemScheduler*>(m_scheduler.Get());
    }
    return Implements::QueryInterface(id);
}

// Borrowed capabilities, answered without touching a reference count. Each ID
// carries both the interface's canonical name and its InterfaceSignatureHash, so
// a caller built against a different declaration of ILogger does not get a
// pointer it would misread -- it gets nullptr.
void* Engine::Borrow(InterfaceID id) const noexcept {
    if (!LendsInterface(id)) return nullptr;
    if (id == InterfaceIdOf<ILogger>()) {
        return m_logger.Get();
    }
    if (id == InterfaceIdOf<IProfiler>()) {
        return m_profiler.Get();
    }
    if (id == InterfaceIdOf<ITaskSystem>()) {
        return m_tasks.Get();
    }
    if (id == InterfaceIdOf<IServiceRegistry>()) {
        return m_services.Get();
    }
    if (id == InterfaceIdOf<IEventBus>()) {
        return static_cast<IEventBus*>(m_events.Get());
    }
    if (id == InterfaceIdOf<ISystemScheduler>()) {
        return static_cast<ISystemScheduler*>(m_scheduler.Get());
    }
    return this->BorrowDispatch(id);
}

void Engine::TraceDiagnostics() const noexcept {
    m_engine->TraceDiagnostics();
}

Engine::Engine(
    std::unique_ptr<ZHLN::Engine> engine,
    Ref<ILogger>                  logger,
    Ref<IServiceRegistry>         services,
    Ref<EventBusAdapter>          events,
    Ref<SystemSchedulerAdapter>   scheduler
) noexcept
    : m_logger(std::move(logger))
    , m_engine(std::move(engine))
    , m_services(std::move(services))
    , m_events(std::move(events))
    , m_scheduler(std::move(scheduler))
    , m_profiler(Ref<IProfiler>::Adopt(new (std::nothrow) ProfilerAdapter()))
    , m_tasks(Ref<ITaskSystem>::Adopt(new (std::nothrow) TaskSystemAdapter())) {
    if (m_engine != nullptr) {
        PublishEngineComponents(*m_engine);
    }
}

// ---------------------------------------------------------------- IEngine
bool Engine::IsRunning() const noexcept {
    return m_engine->IsRunning();
}

void Engine::ProcessEvents() noexcept {
    m_engine->ProcessEvents();
}

void Engine::RequestClose() noexcept {
    Session().CloseWindow();
}

Result<void> Engine::Tick(float dt) noexcept {
    const auto outcome = m_engine->Tick(dt);
    if (!outcome) {
        if (outcome.error() == FrameResult::DeviceLost) return Error::DeviceLost;
        return ToComError(outcome.error());
    }
    return Success;
}

void Engine::ClearScene() noexcept {
    m_engine->ClearScene();
}

uint64_t Engine::CurrentFrame() const noexcept { return m_engine->GetCurrentFrame(); }

uint64_t Engine::DeviceGeneration() const noexcept { return m_engine->DeviceGeneration(); }

Result<void> Engine::RecreateGraphicsDevice() noexcept {
    if (m_engine->IsDeviceLost() || Device().IsLost()) {
        LogTo<LogSeverity::Warning>(
            m_logger.Get(), "Engine.Graphics",
            "RecreateGraphicsDevice rejected: the graphics device has already been lost and the engine is closing."
        );
        return Error::DeviceLost;
    }
    if (m_engine->GetDeviceLostPolicy() == DeviceLostPolicy::Terminate) {
        LogTo<LogSeverity::Warning>(
            m_logger.Get(), "Engine.Graphics",
            "RecreateGraphicsDevice rejected: DeviceLostPolicy::Terminate disables CPU resource backups."
        );
        return Error::InvalidArgument;
    }
    if (m_engine->FramePending()) {
        // A frame is in flight. FramePipelineError is the renderer's own
        // vocabulary and this method answers in COM's, so the reason is said
        // out loud here and the caller gets the protocol's failure.
        LogTo<LogSeverity::Warning>(
            m_logger.Get(), "Engine.Graphics",
            "RecreateGraphicsDevice rejected: a frame is in progress; finish or cancel it first."
        );
        return ToComError(FramePipelineError::FrameInProgress);
    }
    // A deliberate reset runs on a device that still works: drain it before
    // the renderer is torn down, or the teardown frees resources the GPU is
    // still executing against. Recovery paths pass false instead.
    const auto result = m_engine->HandleDeviceLost(/*drainDevice=*/true);
    if (!result) {
        m_engine->EnterFatalDeviceLost(/*emitObservedChannel=*/false, result.error());
        return Error::DeviceLost;
    }
    return Success;
}

Result<WindowID> Engine::AddWindow(const ChainInNode* chain) noexcept {
    if (m_engine->IsDeviceLost()) return Error::DeviceLost;
    const auto info = ReadNode<WindowCreateInfo>(chain);
    if (!info.HasValue()) return ToComError(info.Error());
    if (!Valid(info.Value().title)) return Error::NullArgument;
    if (info.Value().width == 0 || info.Value().height == 0 || info.Value().title.size >= 32) return Error::InvalidArgument;
    const auto id = m_engine->AddWindow(String32(Text(info.Value().title)), info.Value().width, info.Value().height, info.Value().fullscreen);
    if (id == WindowID {}) return Error::InvalidArgument;
    return id;
}

void Engine::RemoveWindow(WindowID window) noexcept {
    if (window == WindowID::Primary) return;
    Session().SetWindowFileDropHandler(window, nullptr, nullptr);
    m_dropSubscriptions.erase(window);
    m_engine->RemoveWindow(window);
}

bool Engine::IsWindowRunning(WindowID window) const noexcept { return Session().WindowRunning(window); }

void Engine::CloseWindow(WindowID window) noexcept { Session().CloseWindow(window); }

void Engine::FocusWindow(WindowID window) noexcept { Session().FocusWindow(window); }

void Engine::SetCursorMode(WindowID window, CursorMode mode) noexcept { Session().SetWindowCursorMode(window, mode); }

CursorMode Engine::GetCursorMode(WindowID window) const noexcept { return Session().WindowCursorMode(window); }

void Engine::CaptureMouse(WindowID window, bool captured) noexcept { Session().CaptureWindowMouse(window, captured); }

bool Engine::IsMouseCaptured(WindowID window) const noexcept { return Session().WindowMouseCaptured(window); }

Result<void> Engine::SetClipboardText(StringView text) noexcept {
    if (!Valid(text)) return Error::NullArgument;
    Session().SetClipboard(Text(text));
    return Success;
}

Result<IArrayView<char>*> Engine::ReadClipboardText() const noexcept {
    const auto text = Session().Clipboard();
    return MakeCharArrayView(text);
}

void Engine::SetFileDropCallback(WindowID window, FileDropCallback callback, void* userdata) noexcept {
    if (!WindowExists(window)) return;
    // Detach before releasing the stable userdata object. A callback may
    // replace/remove itself; the trampoline copies call state first.
    Session().SetWindowFileDropHandler(window, nullptr, nullptr);
    m_dropSubscriptions.erase(window);
    if (!callback) return;
    auto subscription = std::make_unique<DropSubscription>(DropSubscription {window, callback, userdata});
    auto* stable = subscription.get();
    m_dropSubscriptions.emplace(window, std::move(subscription));
    Session().SetWindowFileDropHandler(window, +[](void* opaque, const FileDrop* files, uint32_t count) {
        const auto call = *static_cast<const DropSubscription*>(opaque);
        std::vector<FileDropView> views;
        views.reserve(count);
        for (uint32_t i = 0; i < count; ++i) {
            const auto& file = files[i];
            views.push_back({StringView(file.format), StringView(file.fileName), StringView(file.sourcePath)});
        }
        call.callback(call.userdata, call.window, views);
    }, stable);
}

HostInputInfo Engine::ReadHostInput(WindowID window, bool consume) noexcept {
    if (!WindowExists(window)) return {};
    const auto state = consume ? Session().ConsumeWindowInput(window) : Session().WindowKeyboardMouse(window);
    HostInputInfo info;
    info.mouseX = state.mouseX; info.mouseY = state.mouseY; info.mouseWheel = state.mouseWheel;
    info.modifiers = state.Modifiers();
    for (uint32_t i = 0; i < kKeyCodeCount; ++i) info.keyDown[i] = state.IsKeyDown(static_cast<KeyCode>(i));
    for (size_t i = 0; i < state.queuedInputCount; ++i) {
        const auto& event = state.queuedInput[i];
        if (event.isChar) { if (info.characterCount < 64) info.characters[info.characterCount++] = event.codepoint; }
        else if (info.pressedKeyCount < 64) info.pressedKeys[info.pressedKeyCount++] = event.key;
    }
    return info;
}

void Engine::SubmitUI(WindowID window, const ChainInNode* chain) noexcept {
    if (!WindowExists(window)) return;
    const auto reportInvalid = [&]([[maybe_unused]] std::string_view detail) noexcept {
        if constexpr (isDev) {
            LogTo<LogSeverity::Warning>(m_logger.Get(), "Engine.UI", "SubmitUI skipped invalid submission: {}", detail);
        }
    };
    const auto info = ReadNode<UISubmitInfo>(chain);
    if (!info.HasValue()) {
        reportInvalid("Malformed UISubmitInfo chain");
        return;
    }
    const auto& ui = info.Value();
    if (!Valid(ui.batches) || !Valid(ui.positions) || !Valid(ui.surfaces)) {
        reportInvalid("Null UI buffer span");
        return;
    }
    if (ui.positions.size != ui.surfaces.size) {
        reportInvalid("UI position/surface count mismatch");
        return;
    }
    for (const auto& batch: std::span<const UIBatch>(ui.batches)) {
        if (batch.vertexStart > ui.positions.size || batch.vertexCount > ui.positions.size - batch.vertexStart || batch.vertexCount % 3 != 0) {
            reportInvalid("UI batch out of bounds or non-triangle vertex count");
            return;
        }
    }
    Session().SyncWindowCaptureFlags(window, ui.wantsCaptureKeyboard, ui.wantsCaptureMouse);
    Device().SubmitUI(window, UIDrawData {.batches = ui.batches, .positions = ui.positions, .surfaces = ui.surfaces,
        .wantsCaptureMouse = ui.wantsCaptureMouse, .wantsCaptureKeyboard = ui.wantsCaptureKeyboard}, ui.append);
}

// ----------------------------------------------------------------- windows
WindowID Engine::PrimaryWindow() const noexcept {
    return WindowID::Primary;
}

IArrayView<WindowID>* Engine::ListWindows() const noexcept {
    return MakeArrayViewCopy<WindowID>(m_engine->WindowIDs());
}

Extent2D Engine::WindowExtent(WindowID window) const noexcept { return Session().WindowExtent(window); }

bool Engine::IsWindowFocused(WindowID window) const noexcept { return Session().WindowFocused(window); }

Engine::~Engine() {
  // Release all registered COM services in strict reverse registration
  // order, then remove any dynamic plugin systems and clear buffered events
  // while the engine and logger are still alive.
  if (m_services) {
      m_services->ClearServices();
  }
  if (m_scheduler) {
      m_scheduler->Detach();
  }
  if (m_events) {
      m_events->DetachBus();
  }
  for (const auto& [window, subscription]: m_dropSubscriptions)
      Session().SetWindowFileDropHandler(window, nullptr, nullptr);
}

} // namespace ZHLN::COM
