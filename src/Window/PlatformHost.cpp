// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Presentation/Target.hpp"
#include "TTY/Backend.hpp"
#include <GLFW/glfw3.h>
#include <Zahlen/Core/Platform.hpp>
#include <Core/EngineLog.hpp>
#include "Window/Log.hpp"
#include <Window/PlatformHost.hpp>
#include <Window/Window.hpp>
#include <algorithm>
#include <memory>
#include <string>
#include <utility>
#include <variant>

namespace ZHLN {

namespace {

// The three session backends share the surface every session can answer --
// Valid/IsRunning/PollEvents/Close/Target/cursor mode/mouse capture/clipboard -- so
// `PlatformHost` dispatches those through one generic visitor instead of a lambda per
// alternative reaching into that alternative's fields. The operations only a windowed
// session has (Focus/IsFocused/WantsQuitProcess/AcknowledgeQuitProcess/file drops) are
// declared on `WindowedBackend` alone: naming the no-op alternatives at the visitor is
// better than giving a class a method that can only ever answer "nothing". The data is
// private either way -- the host calls operations and never reads a backend's fields.
class HeadlessBackend {
  public:
    HeadlessBackend(uint32_t width, uint32_t height) noexcept: _target(PresentationTarget::ForHeadless({.width = width, .height = height})) {
    }

    [[nodiscard]] auto Valid() const noexcept -> bool {
        return true;
    }
    [[nodiscard]] auto IsRunning() const noexcept -> bool {
        return !_target.WasClosed();
    }
    void PollEvents() noexcept {
    }
    void Close() const noexcept {
        _target.Close();
    }
    [[nodiscard]] auto Target() noexcept -> PresentationTarget& {
        return _target;
    }

    void SetCursorMode(CursorMode mode) noexcept {
        _cursorMode = mode;
    }
    [[nodiscard]] auto GetCursorMode() const noexcept -> CursorMode {
        return _cursorMode;
    }
    void CaptureMouse(bool captured) noexcept {
        _mouseCaptured = captured;
    }
    [[nodiscard]] auto IsMouseCaptured() const noexcept -> bool {
        return _mouseCaptured;
    }

    [[nodiscard]] auto GetClipboardText() const -> std::string {
        return _clipboard;
    }
    void SetClipboardText(std::string_view text) {
        _clipboard.assign(text);
    }

  private:
    PresentationTarget _target;
    std::string        _clipboard;
    CursorMode         _cursorMode    = CursorMode::System;
    bool               _mouseCaptured = false;
};

class TTYBackendState {
  public:
    TTYBackendState(uint32_t width, uint32_t height, const WindowInputReceiver& rx) noexcept: _receiver(rx) {
        _ttyContext = TTYBackend::Init(width, height);

        auto surface = NativeSurfaceHandle(DrmTarget {.fd = -1, .connectorId = 0, .crtcId = 0});
        _target      = PresentationTarget::ForTTY(_ttyContext, [](void*) noexcept {}, {.width = width, .height = height}, std::move(surface));
    }

    ~TTYBackendState() {
        ReleaseContext();
    }

    TTYBackendState(TTYBackendState&& other) noexcept:
        _target(std::move(other._target)), _receiver(other._receiver), _ttyContext(std::exchange(other._ttyContext, nullptr)),
        _clipboard(std::move(other._clipboard)), _cursorMode(other._cursorMode) {
    }

    auto operator=(TTYBackendState&& other) noexcept -> TTYBackendState& {
        if (this != &other) {
            ReleaseContext();
            _target     = std::move(other._target);
            _receiver   = other._receiver;
            _ttyContext = std::exchange(other._ttyContext, nullptr);
            _clipboard  = std::move(other._clipboard);
            _cursorMode = other._cursorMode;
        }
        return *this;
    }

    TTYBackendState(const TTYBackendState&)                    = delete;
    auto operator=(const TTYBackendState&) -> TTYBackendState& = delete;

    [[nodiscard]] auto Valid() const noexcept -> bool {
        return _ttyContext != nullptr;
    }
    [[nodiscard]] auto IsRunning() const noexcept -> bool {
        return !_target.WasClosed() && _ttyContext != nullptr && TTYBackend::IsRunning(_ttyContext);
    }
    void PollEvents() noexcept {
        if (_ttyContext != nullptr) {
            const Extent2D extent = _target.GetFramebufferExtent();
            TTYBackend::SetScreenSize(_ttyContext, extent.width, extent.height);
            TTYBackend::ProcessEvents(_ttyContext, _receiver);
        }
    }
    void Close() const noexcept {
        _target.Close();
    }
    [[nodiscard]] auto Target() noexcept -> PresentationTarget& {
        return _target;
    }

    void SetCursorMode(CursorMode mode) noexcept {
        _cursorMode = mode;
    }
    [[nodiscard]] auto GetCursorMode() const noexcept -> CursorMode {
        return _cursorMode;
    }
    void CaptureMouse(bool captured) noexcept {
        if (_ttyContext != nullptr) {
            TTYBackend::SetMouseCaptured(_ttyContext, captured);
        }
    }
    [[nodiscard]] auto IsMouseCaptured() const noexcept -> bool {
        return _ttyContext != nullptr && TTYBackend::IsMouseCaptured(_ttyContext);
    }

    [[nodiscard]] auto GetClipboardText() const -> std::string {
        return _clipboard;
    }
    void SetClipboardText(std::string_view text) {
        _clipboard.assign(text);
    }

  private:
    void ReleaseContext() noexcept {
        if (_ttyContext != nullptr) {
            TTYBackend::Shutdown(_ttyContext);
            _ttyContext = nullptr;
        }
    }

    PresentationTarget  _target;
    WindowInputReceiver _receiver;
    void*               _ttyContext = nullptr;
    std::string         _clipboard;
    CursorMode          _cursorMode = CursorMode::Custom;
};

class WindowedBackend {
  public:
    explicit WindowedBackend(std::unique_ptr<Window> win) noexcept: _window(std::move(win)) {
    }

    [[nodiscard]] auto Valid() const noexcept -> bool {
        return _window != nullptr && _window->GetNativeHandle() != nullptr;
    }
    [[nodiscard]] auto IsRunning() const noexcept -> bool {
        return _window != nullptr && _window->IsRunning();
    }
    void PollEvents() noexcept {
        glfwPollEvents();
        if (_window != nullptr) {
            _window->ProcessEvents();
        }
    }
    void Close() const noexcept {
        _window->Close();
    }
    void Focus() noexcept {
        if (_window != nullptr) {
            _window->Focus();
        }
    }
    [[nodiscard]] auto IsFocused() const noexcept -> bool {
        return _window != nullptr && _window->IsFocused();
    }
    [[nodiscard]] auto WantsQuitProcess() const noexcept -> bool {
        return _window != nullptr && _window->WantsQuitProcess();
    }
    void AcknowledgeQuitProcess() noexcept {
        if (_window != nullptr) {
            _window->AcknowledgeQuitProcess();
        }
    }
    void SetFileDropHandler(void (*handler)(void* userdata, const FileDrop* files, uint32_t count), void* userdata) noexcept {
        if (_window != nullptr) {
            _window->SetFileDropHandler(handler, userdata);
        }
    }

    /// The hosted OS window. `Window` only befriends `PlatformHost`, so the target access
    /// that needs `Window::Target()` has to go back out through the host.
    [[nodiscard]] auto HostedWindow() noexcept -> Window& {
        return *_window;
    }

    void SetCursorMode(CursorMode mode) noexcept {
        if (_window != nullptr) {
            _window->SetCursorMode(mode);
        }
    }
    [[nodiscard]] auto GetCursorMode() const noexcept -> CursorMode {
        return _window != nullptr ? _window->GetCursorMode() : CursorMode::System;
    }
    void CaptureMouse(bool captured) noexcept {
        if (_window != nullptr) {
            _window->CaptureMouse(captured);
        }
    }
    [[nodiscard]] auto IsMouseCaptured() const noexcept -> bool {
        return _window != nullptr && _window->IsMouseCaptured();
    }

    [[nodiscard]] auto GetClipboardText() const -> std::string {
        return _window != nullptr ? _window->GetClipboardText() : std::string {};
    }
    void SetClipboardText(std::string_view text) {
        if (_window != nullptr) {
            _window->SetClipboardText(text);
        }
    }

    /// The hosted OS window, as the answer the one caller actually wants.
    [[nodiscard]] auto AsWindow() noexcept -> ZHLN::Optional<Window&> {
        if (_window == nullptr) {
            return std::nullopt;
        }
        return *_window;
    }
    [[nodiscard]] auto AsWindow() const noexcept -> ZHLN::Optional<const Window&> {
        if (_window == nullptr) {
            return std::nullopt;
        }
        return *_window;
    }

  private:
    std::unique_ptr<Window> _window;
};

} // namespace

struct PlatformHost::Impl {
    using BackendVariant = std::variant<std::monostate, HeadlessBackend, TTYBackendState, WindowedBackend>;

    BackendVariant backend;

    PresentationTarget fallback = PresentationTarget::ForHeadless({.width = 0, .height = 0});
};

PlatformHost::PlatformHost() noexcept: _impl(std::make_unique<Impl>()) {
}

PlatformHost::~PlatformHost() noexcept = default;

PlatformHost::PlatformHost(PlatformHost&& other) noexcept: _impl(std::move(other._impl)) {
    other._impl = std::make_unique<Impl>();
}

auto PlatformHost::operator=(PlatformHost&& other) noexcept -> PlatformHost& {
    if (this != &other) {
        _impl       = std::move(other._impl);
        other._impl = std::make_unique<Impl>();
    }
    return *this;
}

auto PlatformHost::CreateHeadless(uint32_t width, uint32_t height) -> PlatformHost {
    PlatformHost host;
    host._impl->backend = HeadlessBackend(width, height);
    kWindowLog.Info("Headless session started (events=none, window=none)");
    return host;
}

auto PlatformHost::CreateTTY(uint32_t width, uint32_t height, const WindowInputReceiver& receiver) -> PlatformHost {
    PlatformHost host;
    host._impl->backend = TTYBackendState(width, height, receiver);
    if (!host.Valid()) {
        kWindowLog.Warn("TTY session failed (stage=takeover)");
        host._impl->backend = std::monostate {};
        return host;
    }
    kWindowLog.Info("TTY session started (display=kms-drm, input=libevdev)");
    return host;
}

auto PlatformHost::CreateWindowed(const String32& title, uint32_t width, uint32_t height, bool fullscreen, const WindowInputReceiver& receiver)
    -> PlatformHost {
    PlatformHost host;

    auto window = std::make_unique<Window>(title, width, height, fullscreen, receiver, WindowID::Primary);
    if (window->GetNativeHandle() == nullptr) {
        kWindowLog.Warn("Windowed session failed (stage=os-window-create)");
        return host;
    }
    host._impl->backend = WindowedBackend(std::move(window));
    return host;
}

auto PlatformHost::Valid() const noexcept -> bool {
    return std::visit(
        Overloaded {
            [](const std::monostate&) noexcept -> bool { return false; },
            [](const auto& backend) noexcept -> bool { return backend.Valid(); },
        },
        _impl->backend
    );
}

auto PlatformHost::IsRunning() const noexcept -> bool {
    return std::visit(
        Overloaded {
            [](const std::monostate&) noexcept -> bool { return false; },
            [](const auto& backend) noexcept -> bool { return backend.IsRunning(); },
        },
        _impl->backend
    );
}

void PlatformHost::PollEvents() noexcept {
    std::visit(
        Overloaded {
            [](std::monostate&) noexcept {},
            [](auto& backend) noexcept { backend.PollEvents(); },
        },
        _impl->backend
    );
}

void PlatformHost::Close() const noexcept {
    std::visit(
        Overloaded {
            [](std::monostate&) noexcept {},
            [](auto& backend) noexcept { backend.Close(); },
        },
        _impl->backend
    );
}

auto PlatformHost::Target() noexcept -> PresentationTarget& {
    return std::visit(
        Overloaded {
            [this](std::monostate&) noexcept -> PresentationTarget& { return _impl->fallback; },
            [](HeadlessBackend& backend) noexcept -> PresentationTarget& { return backend.Target(); },
            [](TTYBackendState& backend) noexcept -> PresentationTarget& { return backend.Target(); },
            [this](WindowedBackend& backend) noexcept -> PresentationTarget& { return TargetFor(backend.HostedWindow()); },
        },
        _impl->backend
    );
}

auto PlatformHost::Target() const noexcept -> const PresentationTarget& {
    return const_cast<PlatformHost*>(this)->Target();
}

auto PlatformHost::TargetFor(Window& window) noexcept -> PresentationTarget& {
    return window.Target();
}

auto PlatformHost::GetSize() const noexcept -> Extent2D {
    return Target().GetFramebufferExtent();
}

auto PlatformHost::HasNativeSurface() const noexcept -> bool {
    return Target().GetNativeSurface().Valid();
}

void PlatformHost::SetCursorMode(CursorMode mode) noexcept {
    std::visit(
        Overloaded {
            [](std::monostate&) noexcept {},
            [mode](auto& backend) noexcept { backend.SetCursorMode(mode); },
        },
        _impl->backend
    );
}

auto PlatformHost::GetCursorMode() const noexcept -> CursorMode {
    return std::visit(
        Overloaded {
            [](const std::monostate&) noexcept -> CursorMode { return CursorMode::System; },
            [](const auto& backend) noexcept -> CursorMode { return backend.GetCursorMode(); },
        },
        _impl->backend
    );
}

auto PlatformHost::UsesCustomCursor() const noexcept -> bool {
    return Valid() && GetCursorMode() == CursorMode::Custom && !IsMouseCaptured();
}

void PlatformHost::CaptureMouse(bool captured) noexcept {
    std::visit(
        Overloaded {
            [](std::monostate&) noexcept {},
            [captured](auto& backend) noexcept { backend.CaptureMouse(captured); },
        },
        _impl->backend
    );
}

auto PlatformHost::IsMouseCaptured() const noexcept -> bool {
    return std::visit(
        Overloaded {
            [](const std::monostate&) noexcept -> bool { return false; },
            [](const auto& backend) noexcept -> bool { return backend.IsMouseCaptured(); },
        },
        _impl->backend
    );
}

void PlatformHost::Focus() noexcept {
    // A windowed session is the only one that can take focus, so the alternatives that
    // cannot are named here instead of carrying their own empty methods.
    std::visit(
        Overloaded {
            [](std::monostate&) noexcept {},
            [](HeadlessBackend&) noexcept {},
            [](TTYBackendState&) noexcept {},
            [](WindowedBackend& backend) noexcept { backend.Focus(); },
        },
        _impl->backend
    );
}

auto PlatformHost::IsFocused() const noexcept -> bool {
    return std::visit(
        Overloaded {
            [](const std::monostate&) noexcept -> bool { return true; },
            [](const HeadlessBackend&) noexcept -> bool { return true; },
            [](const TTYBackendState&) noexcept -> bool { return true; },
            [](const WindowedBackend& backend) noexcept -> bool { return backend.IsFocused(); },
        },
        _impl->backend
    );
}

auto PlatformHost::WantsQuitProcess() const noexcept -> bool {
    return std::visit(
        Overloaded {
            [](const std::monostate&) noexcept -> bool { return false; },
            [](const HeadlessBackend&) noexcept -> bool { return false; },
            [](const TTYBackendState&) noexcept -> bool { return false; },
            [](const WindowedBackend& backend) noexcept -> bool { return backend.WantsQuitProcess(); },
        },
        _impl->backend
    );
}

void PlatformHost::AcknowledgeQuitProcess() noexcept {
    std::visit(
        Overloaded {
            [](std::monostate&) noexcept {},
            [](HeadlessBackend&) noexcept {},
            [](TTYBackendState&) noexcept {},
            [](WindowedBackend& backend) noexcept { backend.AcknowledgeQuitProcess(); },
        },
        _impl->backend
    );
}

auto PlatformHost::GetClipboardText() const -> std::string {
    return std::visit(
        Overloaded {
            [](const std::monostate&) -> std::string { return {}; },
            [](const auto& backend) -> std::string { return backend.GetClipboardText(); },
        },
        _impl->backend
    );
}

void PlatformHost::SetClipboardText(std::string_view text) {
    std::visit(
        Overloaded {
            [](std::monostate&) {},
            [text](auto& backend) { backend.SetClipboardText(text); },
        },
        _impl->backend
    );
}

void PlatformHost::SetFileDropHandler(void (*handler)(void* userdata, const FileDrop* files, uint32_t count), void* userdata) noexcept {
    std::visit(
        Overloaded {
            [](std::monostate&) noexcept {},
            [](HeadlessBackend&) noexcept {},
            [](TTYBackendState&) noexcept {},
            [handler, userdata](WindowedBackend& backend) noexcept { backend.SetFileDropHandler(handler, userdata); },
        },
        _impl->backend
    );
}

auto PlatformHost::SetGamepadRumble(GamepadSlot slot, [[maybe_unused]] const GamepadRumble& rumble) noexcept -> bool {
    if (!slot.IsValid()) {
        return false;
    }
#if defined(_WIN32)
    struct XInputVibration {
        uint16_t wLeftMotorSpeed;
        uint16_t wRightMotorSpeed;
    };
    using XInputSetStateFn = unsigned long(__stdcall*)(unsigned long, XInputVibration*);

    static XInputSetStateFn s_xinputSetState = []() noexcept -> XInputSetStateFn {
        HMODULE mod = LoadLibraryW(L"xinput1_4.dll");
        if (mod == nullptr) {
            mod = LoadLibraryW(L"xinput9_1_0.dll");
        }
        if (mod == nullptr) {
            return nullptr;
        }
        return reinterpret_cast<XInputSetStateFn>(GetProcAddress(mod, "XInputSetState"));
    }();

    if (s_xinputSetState != nullptr) {
        XInputVibration vib {
            .wLeftMotorSpeed  = static_cast<uint16_t>(std::clamp(rumble.lowFrequency, 0.0f, 1.0f) * 65535.0f),
            .wRightMotorSpeed = static_cast<uint16_t>(std::clamp(rumble.highFrequency, 0.0f, 1.0f) * 65535.0f),
        };
        return s_xinputSetState(static_cast<unsigned long>(slot), &vib) == 0UL;
    }
#endif
    return false;
}

auto PlatformHost::AsWindow() noexcept -> ZHLN::Optional<Window&> {
    if (auto* backend = std::get_if<WindowedBackend>(&_impl->backend)) {
        return backend->AsWindow();
    }
    return std::nullopt;
}

auto PlatformHost::AsWindow() const noexcept -> ZHLN::Optional<const Window&> {
    if (const auto* backend = std::get_if<WindowedBackend>(&_impl->backend)) {
        return backend->AsWindow();
    }
    return std::nullopt;
}

} // namespace ZHLN
