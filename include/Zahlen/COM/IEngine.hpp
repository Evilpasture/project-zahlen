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
#include <Zahlen/Core/COM/Contract.hpp>
#include <Zahlen/Core/COM/IObject.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <concepts>
#include <cstdint>
#include <expected>
#include <vector>

namespace ZHLN {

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
struct IActionContext;
struct IState;
struct IDebugDraw;
struct IServiceRegistry;
struct ISystemScheduler;
struct IEventBus;

struct IEngine: COM::IObject {
    [[nodiscard]] virtual bool IsRunning() const noexcept = 0;
    virtual void               ProcessEvents() noexcept   = 0;
    // Asks the platform host to close. IsRunning() reports false from the
    // next ProcessEvents(); nothing else a consumer can call ever made it
    // false, so without this no COM-driven loop could terminate.
    virtual void         RequestClose() noexcept = 0;
    virtual COM::Result<void> Tick(float dt) noexcept = 0;
    virtual void         ClearScene() noexcept   = 0;

    // Borrowed, not retained. Verifies BOTH InterfaceIdOf<Iface>() and the
    // full transitive closure ContractHashOf<Iface>() (including returned view
    // interfaces and Span<T> element layouts) without touching the reference
    // count. Returns nullptr if the interface is unsupported or its ABI
    // contract has drifted. Must not be Released; use Query<T>() / Ref<T>::As()
    // when you need an independent owning reference.
    [[nodiscard]] virtual void* Borrow(COM::InterfaceID id, uint64_t contractHash) noexcept = 0;

    template <typename Iface>
    [[nodiscard]] auto Borrow() noexcept -> Iface* {
        static_assert(
            requires { sizeof(Iface); },
            "Include the subsystem COM header before borrowing this interface."
        );
        return static_cast<Iface*>(Borrow(COM::InterfaceIdOf<Iface>(), COM::ContractHashOf<Iface>()));
    }

    // Deferred-lookup inline accessors preserve IEngine.hpp's minimal forward
    // declarations while binding each caller to the concrete InterfaceContract
    // specialization from the subsystem header it includes.
    template <typename L = ILogger>
        requires std::same_as<L, ILogger>
    [[nodiscard]] auto Logger() noexcept -> L* {
        return Borrow<L>();
    }

    template <typename G = IGraphicsDevice>
        requires std::same_as<G, IGraphicsDevice>
    [[nodiscard]] auto Graphics() noexcept -> G* {
        return Borrow<G>();
    }

    template <typename E = IEntities>
        requires std::same_as<E, IEntities>
    [[nodiscard]] auto Entities() noexcept -> E* {
        return Borrow<E>();
    }

    template <typename S = ISimulation>
        requires std::same_as<S, ISimulation>
    [[nodiscard]] auto Simulation() noexcept -> S* {
        return Borrow<S>();
    }

    template <typename A = IAudioDevice>
        requires std::same_as<A, IAudioDevice>
    [[nodiscard]] auto Audio() noexcept -> A* {
        return Borrow<A>();
    }

    template <typename A = IActionContext>
        requires std::same_as<A, IActionContext>
    [[nodiscard]] auto Actions() noexcept -> A* {
        return Borrow<A>();
    }

    template <typename S = IState>
        requires std::same_as<S, IState>
    [[nodiscard]] auto State() noexcept -> S* {
        return Borrow<S>();
    }

    template <typename D = IDebugDraw>
        requires std::same_as<D, IDebugDraw>
    [[nodiscard]] auto Debug() noexcept -> D* {
        return Borrow<D>();
    }

    // Borrowed: engine-owned generic COM service registry. Host code and
    // plugins register cross-cutting services here and query them across DSO
    // boundaries. Valid while the engine lives; cleared at teardown before the
    // engine destroys its internal subsystems.
    template <typename R = IServiceRegistry>
        requires std::same_as<R, IServiceRegistry>
    [[nodiscard]] auto Services() noexcept -> R* {
        return Borrow<R>();
    }

    // Borrowed: parallel ECS system scheduler targeting UpdateGraph /
    // RenderGraph with automatic component/event hazard analysis.
    template <typename S = ISystemScheduler>
        requires std::same_as<S, ISystemScheduler>
    [[nodiscard]] auto Scheduler() noexcept -> S* {
        return Borrow<S>();
    }

    // Borrowed: thread-safe, double-buffered typed COM event channel bus.
    template <typename E = IEventBus>
        requires std::same_as<E, IEventBus>
    [[nodiscard]] auto Events() noexcept -> E* {
        return Borrow<E>();
    }

    // Zero FPS means uncapped. The frame and generation counters are reads,
    // not a way for a host to advance engine or device state.
    virtual void                   SetMaxFramesPerSecond(uint32_t fps) noexcept = 0;
    [[nodiscard]] virtual uint32_t MaxFramesPerSecond() const noexcept          = 0;
    [[nodiscard]] virtual uint64_t CurrentFrame() const noexcept                = 0;
    [[nodiscard]] virtual uint64_t DeviceGeneration() const noexcept            = 0;
    // Explicit, synchronous renderer recreation between frames (also useful
    // for controlled resets). CPU scene state survives. Host assets must poll
    // DeviceGeneration and re-upload before ticking/rendering their next frame.
    virtual COM::Result<void> RecreateGraphicsDevice() noexcept = 0;

    // Registration tokens belong to this engine. Null callbacks are rejected;
    // unknown/zero tokens are inert on removal. Callbacks run on the recovery
    // caller's thread. Registrations added during notification wait until the
    // next recovery; removals take effect before any later callback runs.
    virtual COM::Result<uint64_t> AddDeviceLostCallback(void (*callback)(void*), void* userdata) noexcept = 0;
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

    virtual COM::Result<WindowID>         AddWindow(const COM::ChainInNode* windowChain) noexcept       = 0;
    virtual void                     RemoveWindow(WindowID window) noexcept                   = 0;
    [[nodiscard]] virtual bool       IsWindowRunning(WindowID window) const noexcept          = 0;
    virtual void                     CloseWindow(WindowID window) noexcept                    = 0;
    virtual void                     FocusWindow(WindowID window) noexcept                    = 0;
    virtual void                     SetCursorMode(WindowID window, CursorMode mode) noexcept = 0;
    [[nodiscard]] virtual CursorMode GetCursorMode(WindowID window) const noexcept            = 0;
    virtual void                     CaptureMouse(WindowID window, bool captured) noexcept    = 0;
    [[nodiscard]] virtual bool       IsMouseCaptured(WindowID window) const noexcept          = 0;
    virtual COM::Result<void>             SetClipboardText(COM::StringView text) noexcept               = 0;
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
    ~IEngine() = default;
};

static_assert(COM::AuditInterfaceABI<IEngine>(), "IEngine violates the COM ABI rules.");

} // namespace ZHLN
