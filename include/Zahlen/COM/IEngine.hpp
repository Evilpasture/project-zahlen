// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/COM/IEngine.hpp
//
// The root of the public API. One object implements this and every capability
// interface, so Graphics() and Query<IGraphicsDevice>() reach the same
// subobject of the same allocation and a capability costs nothing to obtain.

#include <Zahlen/COM/Types.hpp>
#include <Zahlen/Core/COM/Contract.hpp>
#include <Zahlen/Core/COM/IObject.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <concepts>
#include <cstdint>

namespace ZHLN {

// Forward declarations, not includes: IEngine is included by nearly every
// consumer and the logging interface brings the format surface with it. A
// caller that *uses* the returned object -- rather than handing the pointer
// straight back to the engine -- includes <Zahlen/COM/ILogger.hpp> itself.
//
// There is no Errors() accessor or COM error registry: failures arrive typed
// in COM::Result<T, E> and their text through ILogger, so the engine-internal
// error carrier (src/Core/ErrorCode.hpp) never crosses this boundary.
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
struct ITaskSystem;
struct IEventBus;
struct IWindowHost;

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

    // Borrowed: synchronous work-stealing parallel-for backed by the engine's
    // fiber TaskSystem. Include <Zahlen/COM/ITaskSystem.hpp> to use it.
    template <typename T = ITaskSystem>
        requires std::same_as<T, ITaskSystem>
    [[nodiscard]] auto Tasks() noexcept -> T* {
        return Borrow<T>();
    }

    // Borrowed: thread-safe, double-buffered typed COM event channel bus.
    template <typename E = IEventBus>
        requires std::same_as<E, IEventBus>
    [[nodiscard]] auto Events() noexcept -> E* {
        return Borrow<E>();
    }

    // Borrowed: OS window / cursor / clipboard / host-input / UI submission
    // capability. Kept off IEngine's vtable so headless and gameplay consumers
    // do not depend on HostTypes; include <Zahlen/COM/IWindowHost.hpp> to use it.
    template <typename W = IWindowHost>
        requires std::same_as<W, IWindowHost>
    [[nodiscard]] auto WindowHost() noexcept -> W* {
        return Borrow<W>();
    }

    // The frame counter is read-only; hosts cannot advance engine state through
    // it.
    [[nodiscard]] virtual uint64_t CurrentFrame() const noexcept = 0;

  protected:
    ~IEngine() = default;
};

static_assert(COM::AuditInterfaceABI<IEngine>(), "IEngine violates the COM ABI rules.");

} // namespace ZHLN
