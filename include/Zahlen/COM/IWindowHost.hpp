// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/COM/IWindowHost.hpp
//
// OS window, cursor, clipboard, file-drop, host-input and immediate-mode UI
// submission capability. This is intentionally separate from IEngine: hosts
// that never open a window (headless simulation, gameplay plugins, tests)
// should not have their root engine contract depend on HostTypes or window
// view layouts. The same engine allocation implements this interface; obtain
// it with IEngine::WindowHost() or IEngine::Borrow<IWindowHost>().

#include <Zahlen/COM/HostTypes.hpp>
#include <Zahlen/COM/Types.hpp>
#include <Zahlen/Core/COM/ArrayView.hpp>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Core/COM/Contract.hpp>
#include <Zahlen/Core/COM/IObject.hpp>
#include <Zahlen/Core/COM/Ref.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>

#include <cstdint>
#include <expected>
#include <string>
#include <type_traits>
#include <vector>

namespace ZHLN {

struct IWindowHost : COM::IObject {
    // A consumer addresses a window by WindowID, never by a Window*: the engine
    // owns windows, adds and removes them while it runs, and a pointer taken
    // from one call is not valid for the next. WindowID::Primary always exists;
    // the rest are minted by AddWindow.
    [[nodiscard]] virtual WindowID PrimaryWindow() const noexcept = 0;

    // Returns a refcounted view over all active window IDs in window order
    // (primary first).
    [[nodiscard]] virtual COM::IArrayView<WindowID>* ListWindows() const noexcept = 0;

    [[nodiscard]] auto WindowsView() const noexcept -> COM::Ref<COM::IArrayView<WindowID>> {
        return COM::AdoptArrayView<WindowID>(ListWindows());
    }

    [[nodiscard]] auto Windows() const -> std::vector<WindowID> {
        return COM::CollectArrayView<WindowID>(ListWindows());
    }

    // The drawable extent of a window. A zero extent means the window is
    // minimized or not presentable; drawing into it is a no-op, not an error.
    [[nodiscard]] virtual Extent2D WindowExtent(WindowID window) const noexcept = 0;

    // The window's keyboard/mouse focus, which is what a consumer needs to
    // decide whether its own input belongs to this window.
    [[nodiscard]] virtual bool IsWindowFocused(WindowID window) const noexcept = 0;

    virtual COM::Result<WindowID> AddWindow(const COM::ChainInNode* windowChain) noexcept = 0;
    virtual void                  RemoveWindow(WindowID window) noexcept                   = 0;
    [[nodiscard]] virtual bool    IsWindowRunning(WindowID window) const noexcept          = 0;
    virtual void                  CloseWindow(WindowID window) noexcept                    = 0;
    virtual void                  FocusWindow(WindowID window) noexcept                    = 0;
    virtual void                  SetCursorMode(WindowID window, CursorMode mode) noexcept = 0;
    [[nodiscard]] virtual CursorMode GetCursorMode(WindowID window) const noexcept          = 0;
    virtual void                  CaptureMouse(WindowID window, bool captured) noexcept     = 0;
    [[nodiscard]] virtual bool    IsMouseCaptured(WindowID window) const noexcept           = 0;
    virtual COM::Result<void>     SetClipboardText(COM::StringView text) noexcept           = 0;

    // Exact UTF-8 bytes, no trailing NUL.
    [[nodiscard]] virtual COM::Result<COM::IArrayView<char>*> ReadClipboardText() const noexcept = 0;

    [[nodiscard]] auto ClipboardText() const -> std::expected<std::string, COM::Error> {
        return COM::CollectStringView(ReadClipboardText());
    }

    // Views and their nested spans live only during callback. Null clears it;
    // unknown or closed window handles are ignored.
    virtual void SetFileDropCallback(WindowID window, FileDropCallback callback, void* userdata) noexcept = 0;

    // Physical snapshot; consume clears only this window's queued UI keys/text.
    // Mouse/button state is never consumed. Returns zeroed state when headless
    // or when `window` is not open.
    [[nodiscard]] virtual HostInputInfo ReadHostInput(WindowID window, bool consume) noexcept = 0;

    // Supported chain: UISubmitInfo. Validates and copies all geometry now;
    // closed/headless windows are ignored and malformed buffers assert in dev.
    virtual void SubmitUI(WindowID window, const COM::ChainInNode* uiChain) noexcept = 0;

    auto AddWindow(const WindowCreateInfo& info) noexcept -> COM::Result<WindowID> {
        return AddWindow(COM::InChain(info));
    }

    void SubmitUI(WindowID window, const UISubmitInfo& info) noexcept {
        SubmitUI(window, COM::InChain(info));
    }

  protected:
    ~IWindowHost() = default;
};

static_assert(COM::AuditInterfaceABI<IWindowHost>(), "IWindowHost violates the COM ABI rules.");

} // namespace ZHLN

namespace ZHLN::COM {

template <>
struct InterfaceContract<IWindowHost> {
    [[nodiscard]] static consteval auto Hash() noexcept -> uint64_t {
        return CombinedContractHash<
            IWindowHost,
            IArrayView<WindowID>,
            IArrayView<char>>();
    }
};

} // namespace ZHLN::COM
