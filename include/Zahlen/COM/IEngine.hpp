// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/COM/IEngine.hpp
//
// The root of the public API. One object implements this and every capability
// interface, so Graphics() and Query<IGraphicsDevice>() reach the same
// subobject of the same allocation and a capability costs nothing to obtain.

#include <Zahlen/COM/HostTypes.hpp>
#include <Zahlen/COM/Types.hpp>
#include <Zahlen/Core/COM/ArrayView.hpp>
#include <Zahlen/Core/COM/IObject.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <cstdint>
#include <expected>
#include <vector>

namespace ZHLN::COM {

// Forward declarations, not includes: IEngine is included by nearly every
// consumer and the logging interface brings the format surface with it. A
// caller that *uses* the returned object -- rather than handing the pointer
// straight back to the engine -- includes <Zahlen/COM/ILogger.hpp> itself.
//
// There is no Errors() accessor. The registry is the engine's own object
// (src/engine/com/IErrorRegistry.hpp) and nothing in this interface returns it:
// failures arrive typed in COM::Result<T, E> and their text through ILogger, so
// the proprietary model never has to be named to use the engine.
struct ILogger;
struct ILoggerHub;
struct IGraphicsDevice;
struct IEntities;
struct ISimulation;
struct IAudioDevice;
struct IAssetLibrary;
struct IActionContext;
struct IState;
struct IDebugDraw;

struct IEngine: IObject {
    [[nodiscard]] virtual bool IsRunning() const noexcept = 0;
    virtual void               ProcessEvents() noexcept   = 0;
    // Asks the platform host to close. IsRunning() reports false from the
    // next ProcessEvents(); nothing else a consumer can call ever made it
    // false, so without this no COM-driven loop could terminate.
    virtual void         RequestClose() noexcept = 0;
    virtual Result<void> Tick(float dt) noexcept = 0;
    virtual void         ClearScene() noexcept   = 0;

    // Borrowed, not retained. These are the same object as this IEngine, so
    // they live exactly as long as the reference you already hold and must not
    // be Released. Use Query<T>() / Ref<T>::As<T>() when you want to own one
    // independently; that path adds a reference the way COM expects.
    // Borrowed: owned by whoever created the engine (or by the engine
    // itself when the factory made defaults). Valid while the engine lives.
    [[nodiscard]] virtual ILogger*         Logger() noexcept     = 0;
    [[nodiscard]] virtual IGraphicsDevice* Graphics() noexcept   = 0;
    [[nodiscard]] virtual IEntities*       Entities() noexcept   = 0;
    [[nodiscard]] virtual ISimulation*     Simulation() noexcept = 0;
    [[nodiscard]] virtual IAudioDevice*    Audio() noexcept      = 0;
    [[nodiscard]] virtual IAssetLibrary*   Assets() noexcept     = 0;
    [[nodiscard]] virtual IActionContext*  Actions() noexcept    = 0;
    [[nodiscard]] virtual IState*          State() noexcept      = 0;

    [[nodiscard]] virtual IDebugDraw* Debug() noexcept = 0;

    // Zero FPS means uncapped. The frame and generation counters are reads,
    // not a way for a host to advance engine or device state.
    virtual void                   SetMaxFramesPerSecond(uint32_t fps) noexcept = 0;
    [[nodiscard]] virtual uint32_t MaxFramesPerSecond() const noexcept          = 0;
    [[nodiscard]] virtual uint64_t CurrentFrame() const noexcept                = 0;
    [[nodiscard]] virtual uint64_t DeviceGeneration() const noexcept            = 0;
    // Explicit, synchronous renderer recreation between frames (also useful
    // for controlled resets). CPU scene state survives. Host assets must poll
    // DeviceGeneration and re-upload before ticking/rendering their next frame.
    virtual Result<void> RecreateGraphicsDevice() noexcept = 0;

    // Registration tokens belong to this engine. Null callbacks are rejected;
    // unknown/zero tokens are inert on removal. Callbacks run on the recovery
    // caller's thread. Registrations added during notification wait until the
    // next recovery; removals take effect before any later callback runs.
    virtual Result<uint64_t> AddDeviceLostCallback(void (*callback)(void*), void* userdata) noexcept = 0;
    virtual void             RemoveDeviceLostCallback(uint64_t token) noexcept                       = 0;

    // --- windows -----------------------------------------------------------
    //
    // A consumer addresses a window by WindowID, never by a Window*: the engine
    // owns windows, adds and removes them while it runs, and a pointer taken
    // from one call is not valid for the next. WindowID::Primary always exists;
    // the rest are minted by AddWindow.
    [[nodiscard]] virtual WindowID PrimaryWindow() const noexcept = 0;

    // Returns a refcounted view over all active window IDs in window order
    // (primary first).
    [[nodiscard]] virtual IArrayView<WindowID>* WindowsRaw() const noexcept = 0;

    [[nodiscard]] auto WindowsView() const noexcept -> Ref<IArrayView<WindowID>> {
        return AdoptArrayView<WindowID>(WindowsRaw());
    }

    [[nodiscard]] auto Windows() const -> std::vector<WindowID> {
        return CollectArrayView<WindowID>(WindowsRaw());
    }

    // The drawable extent of a window. A zero extent means the window is
    // minimized or not presentable; drawing into it is a no-op, not an error.
    [[nodiscard]] virtual Extent2D WindowExtent(WindowID window) const noexcept = 0;

    // The window's keyboard/mouse focus, which is what a consumer needs to
    // decide whether its own input belongs to this window.
    [[nodiscard]] virtual bool IsWindowFocused(WindowID window) const noexcept = 0;

    virtual Result<WindowID>         AddWindow(const ChainInNode* windowChain) noexcept       = 0;
    virtual void                     RemoveWindow(WindowID window) noexcept                   = 0;
    [[nodiscard]] virtual bool       IsWindowRunning(WindowID window) const noexcept          = 0;
    virtual void                     CloseWindow(WindowID window) noexcept                    = 0;
    virtual void                     FocusWindow(WindowID window) noexcept                    = 0;
    virtual void                     SetCursorMode(WindowID window, CursorMode mode) noexcept = 0;
    [[nodiscard]] virtual CursorMode GetCursorMode(WindowID window) const noexcept            = 0;
    virtual void                     CaptureMouse(WindowID window, bool captured) noexcept    = 0;
    [[nodiscard]] virtual bool       IsMouseCaptured(WindowID window) const noexcept          = 0;
    virtual Result<void>             SetClipboardText(StringView text) noexcept               = 0;
    // Exact UTF-8 bytes, no trailing NUL.
    [[nodiscard]] virtual Result<IArrayView<char>*> ClipboardTextRaw() const noexcept = 0;

    [[nodiscard]] auto ClipboardText() const -> std::expected<std::string, Error> {
        return CollectStringView(ClipboardTextRaw());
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
    virtual void SubmitUI(WindowID window, const ChainInNode* uiChain) noexcept = 0;

    auto AddWindow(const WindowCreateInfo& info) noexcept -> Result<WindowID> {
        return AddWindow(InChain(info));
    }
    void SubmitUI(WindowID window, const UISubmitInfo& info) noexcept {
        SubmitUI(window, InChain(info));
    }

  protected:
    ~IEngine() = default;
};

static_assert(AuditInterfaceABI<IEngine>(), "IEngine violates the COM ABI rules.");

} // namespace ZHLN::COM
