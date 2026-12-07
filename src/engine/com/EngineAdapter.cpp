// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "EngineCOM.hpp"

#include <engine/EngineLog.hpp>
#include <engine/InputContext.hpp>
#include <engine/KernelSession.hpp>
#include <render/RenderContext.hpp>
#include <window/PlatformHost.hpp>
#include <window/Window.hpp>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <new>
#include <span>
#include <string_view>
#include <vector>

namespace ZHLN::COM {

void* EngineCOM::QueryInterface(InterfaceID id) noexcept {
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

void* EngineCOM::Borrow(InterfaceID id, uint64_t contractHash) noexcept {
    if (id == InterfaceIdOf<ILogger>() && contractHash == ContractHashOf<ILogger>()) {
        return m_logger.Get();
    }
    if (id == InterfaceIdOf<IServiceRegistry>() && contractHash == ContractHashOf<IServiceRegistry>()) {
        return m_services.Get();
    }
    if (id == InterfaceIdOf<IEventBus>() && contractHash == ContractHashOf<IEventBus>()) {
        return static_cast<IEventBus*>(m_events.Get());
    }
    if (id == InterfaceIdOf<ISystemScheduler>() && contractHash == ContractHashOf<ISystemScheduler>()) {
        return static_cast<ISystemScheduler*>(m_scheduler.Get());
    }
    return this->BorrowDispatch(id, contractHash);
}

void EngineCOM::TraceDiagnostics() const noexcept {
    m_engine->TraceDiagnostics();
}

EngineCOM::EngineCOM(
    std::unique_ptr<ZHLN::Engine> engine,
    Ref<ILogger>                  logger,
    Ref<IErrorRegistry>           errors,
    Ref<IServiceRegistry>         services,
    Ref<EventBusAdapter>          events,
    Ref<SystemSchedulerAdapter>   scheduler
) noexcept
    : m_logger(std::move(logger))
    , m_errors(std::move(errors))
    , m_engine(std::move(engine))
    , m_services(std::move(services))
    , m_events(std::move(events))
    , m_scheduler(std::move(scheduler)) {
    if (m_engine != nullptr) {
        PublishEngineComponents(*m_engine);
    }
}

// ---------------------------------------------------------------- IEngine
bool EngineCOM::IsRunning() const noexcept {
    return m_engine->IsRunning();
}

void EngineCOM::ProcessEvents() noexcept {
    m_engine->ProcessEvents();
}

void EngineCOM::RequestClose() noexcept {
    Session().CloseWindow();
}

Result<void> EngineCOM::Tick(float dt) noexcept {
    const auto outcome = m_engine->Tick(dt);
    if (!outcome) return ToComError(outcome.error());
    return Success;
}

void EngineCOM::ClearScene() noexcept {
    m_engine->ClearScene();
}

void EngineCOM::SetMaxFramesPerSecond(uint32_t fps) noexcept { m_engine->SetMaxFramesPerSecond(fps); }

uint32_t EngineCOM::MaxFramesPerSecond() const noexcept { return m_engine->MaxFramesPerSecond(); }

uint64_t EngineCOM::CurrentFrame() const noexcept { return m_engine->GetCurrentFrame(); }

uint64_t EngineCOM::DeviceGeneration() const noexcept { return m_engine->DeviceGeneration(); }

Result<void> EngineCOM::RecreateGraphicsDevice() noexcept {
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
    if (!result) return ToComError(result.error());
    return Success;
}

Result<uint64_t> EngineCOM::AddDeviceLostCallback(void (*callback)(void*), void* userdata) noexcept {
    if (callback == nullptr) return Error::NullArgument;
    if (!m_deviceLostListeners) {
        m_deviceLostListeners = std::make_shared<DeviceLostListeners>();
        // Only one engine hook, irrespective of registration churn. A weak
        // capture cannot prolong listener or COM object lifetime.
        std::weak_ptr<DeviceLostListeners> weak = m_deviceLostListeners;
        m_engine->AddDeviceLostCallback([weak](ZHLN::Engine&) {
            if (auto state = weak.lock()) {
                const auto snapshot = state->entries;
                for (const auto& entry: snapshot) {
                    const auto live = std::ranges::find(state->entries, entry.token, &DeviceLostEntry::token);
                    if (live != state->entries.end()) {
                        // Copy before invoking: callbacks may add/remove
                        // entries and reallocate the live vector.
                        const auto call = *live;
                        call.callback(call.userdata);
                    }
                }
            }
        });
    }
    auto& state = *m_deviceLostListeners;
    if (state.nextToken == 0) return Error::InvalidArgument;
    const uint64_t token = state.nextToken++;
    state.entries.push_back({token, callback, userdata});
    return token;
}

void EngineCOM::RemoveDeviceLostCallback(uint64_t token) noexcept {
    if (m_deviceLostListeners) {
        std::erase_if(m_deviceLostListeners->entries, [token](const auto& entry) { return entry.token == token; });
    }
}

Result<WindowID> EngineCOM::AddWindow(const ChainInNode* chain) noexcept {
    const auto info = ReadNode<WindowCreateInfo>(chain);
    if (!info.HasValue()) return ToComError(info.Error());
    if (!Valid(info.Value().title)) return Error::NullArgument;
    if (info.Value().width == 0 || info.Value().height == 0 || info.Value().title.size >= 32) return Error::InvalidArgument;
    const auto id = m_engine->AddWindow(String32(Text(info.Value().title)), info.Value().width, info.Value().height, info.Value().fullscreen);
    if (id == WindowID {}) return Error::InvalidArgument;
    return id;
}

void EngineCOM::RemoveWindow(WindowID window) noexcept {
    if (window == WindowID::Primary) return;
    Session().SetWindowFileDropHandler(window, nullptr, nullptr);
    m_dropSubscriptions.erase(window);
    m_engine->RemoveWindow(window);
}

bool EngineCOM::IsWindowRunning(WindowID window) const noexcept { return Session().WindowRunning(window); }

void EngineCOM::CloseWindow(WindowID window) noexcept { Session().CloseWindow(window); }

void EngineCOM::FocusWindow(WindowID window) noexcept { Session().FocusWindow(window); }

void EngineCOM::SetCursorMode(WindowID window, CursorMode mode) noexcept { Session().SetWindowCursorMode(window, mode); }

CursorMode EngineCOM::GetCursorMode(WindowID window) const noexcept { return Session().WindowCursorMode(window); }

void EngineCOM::CaptureMouse(WindowID window, bool captured) noexcept { Session().CaptureWindowMouse(window, captured); }

bool EngineCOM::IsMouseCaptured(WindowID window) const noexcept { return Session().WindowMouseCaptured(window); }

Result<void> EngineCOM::SetClipboardText(StringView text) noexcept {
    if (!Valid(text)) return Error::NullArgument;
    Session().SetClipboard(Text(text));
    return Success;
}

Result<IArrayView<char>*> EngineCOM::ReadClipboardText() const noexcept {
    const auto text = Session().Clipboard();
    return MakeCharArrayView(text);
}

void EngineCOM::SetFileDropCallback(WindowID window, FileDropCallback callback, void* userdata) noexcept {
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

HostInputInfo EngineCOM::ReadHostInput(WindowID window, bool consume) noexcept {
    if (!WindowExists(window)) return {};
    const auto state = consume ? Session().InputFor(window).ConsumePhysicalInput() : Session().InputFor(window).SeatKeyboardMouse();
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

void EngineCOM::SubmitUI(WindowID window, const ChainInNode* chain) noexcept {
    if (!WindowExists(window)) return;
    const auto reportInvalid = [this](ErrorCode code, std::string_view detail) noexcept {
        if (m_errors) {
            m_errors->RecordDetail(
                code,
                WireLogSource {.function = StringView("IEngine::SubmitUI"), .channel = StringView("Engine.UI")},
                StringView(detail)
            );
        }
        if constexpr (isDev) {
            LogTo<LogSeverity::Warning>(m_logger.Get(), "Engine.UI", "SubmitUI skipped invalid submission: {}", detail);
        }
    };
    const auto info = ReadNode<UISubmitInfo>(chain);
    if (!info.HasValue()) {
        reportInvalid(info.Error(), "Malformed UISubmitInfo chain");
        return;
    }
    const auto& ui = info.Value();
    if (!Valid(ui.batches) || !Valid(ui.positions) || !Valid(ui.surfaces)) {
        reportInvalid(Error::NullArgument, "Null UI buffer span");
        return;
    }
    if (ui.positions.size != ui.surfaces.size) {
        reportInvalid(Error::InvalidArgument, "UI position/surface count mismatch");
        return;
    }
    for (const auto& batch: std::span<const UIBatch>(ui.batches)) {
        if (batch.vertexStart > ui.positions.size || batch.vertexCount > ui.positions.size - batch.vertexStart || batch.vertexCount % 3 != 0) {
            reportInvalid(Error::InvalidArgument, "UI batch out of bounds or non-triangle vertex count");
            return;
        }
    }
    Session().InputFor(window).SyncCaptureFlags(ui.wantsCaptureKeyboard, ui.wantsCaptureMouse);
    Device().SubmitUI(window, UIDrawData {.batches = ui.batches, .positions = ui.positions, .surfaces = ui.surfaces,
        .wantsCaptureMouse = ui.wantsCaptureMouse, .wantsCaptureKeyboard = ui.wantsCaptureKeyboard}, ui.append);
}

// ----------------------------------------------------------------- windows
WindowID EngineCOM::PrimaryWindow() const noexcept {
    return WindowID::Primary;
}

IArrayView<WindowID>* EngineCOM::ListWindows() const noexcept {
    return MakeArrayViewCopy<WindowID>(m_engine->WindowIDs());
}

Extent2D EngineCOM::WindowExtent(WindowID window) const noexcept { return Session().WindowExtent(window); }

bool EngineCOM::IsWindowFocused(WindowID window) const noexcept { return Session().WindowFocused(window); }

EngineCOM::~EngineCOM() {
  // Release all registered COM services in strict reverse registration
  // order, then remove any dynamic plugin systems and clear buffered events
  // while the engine, logger, and error registry are still alive.
  if (m_services) {
      m_services->ClearServices();
  }
  if (m_scheduler) {
      m_scheduler->DetachEngine();
  }
  if (m_events) {
      m_events->DetachBus();
  }
  for (const auto& [window, subscription]: m_dropSubscriptions)
      Session().SetWindowFileDropHandler(window, nullptr, nullptr);
}

} // namespace ZHLN::COM
