// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/ILogger.hpp>
#include <Zahlen/COM/ISimulation.hpp>
#include <Zahlen/Config.hpp>
#include <Zahlen/Core/COM/Contract.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <concepts>
#include <cstdint>
#include <type_traits>
namespace ZHLN {

struct IEntityLifecycle;
struct IEventBus;
struct IServiceRegistry;
struct ISystemScheduler;
struct ITaskSystem;

struct LogicWorldInfo {
    PhysicsConfig physics {};
    uint32_t      activePhysicsBodies = 0;
};
static_assert(std::is_standard_layout_v<LogicWorldInfo> && std::is_trivially_copyable_v<LogicWorldInfo>);
// A renderer/window/audio-free engine-owned simulation runtime. Capabilities
// (IEntities, IEntityLifecycle, ISimulation, IEventBus, IServiceRegistry,
// ISystemScheduler for PrePhysics/FixedStep/Update, and ILogger) are borrowed
// from this reference-counted owner via contract-checked Borrow, or
// Query/Ref::As may retain them separately. One host thread drives it. No
// registry, World or Jolt object crosses COM.
struct ILogicWorld: COM::IObject {
    [[nodiscard]] virtual void* Borrow(COM::InterfaceID id, uint64_t contractHash) noexcept = 0;

    template <typename Iface>
    [[nodiscard]] auto Borrow() noexcept -> Iface* {
        static_assert(
            requires { sizeof(Iface); },
            "Include the subsystem COM header before borrowing this interface."
        );
        return static_cast<Iface*>(Borrow(COM::InterfaceIdOf<Iface>(), COM::ContractHashOf<Iface>()));
    }

    [[nodiscard]] auto Logger() noexcept -> ILogger* {
        return Borrow<ILogger>();
    }
    [[nodiscard]] auto Entities() noexcept -> IEntities* {
        return Borrow<IEntities>();
    }
    [[nodiscard]] auto Simulation() noexcept -> ISimulation* {
        return Borrow<ISimulation>();
    }
    template <typename L = IEntityLifecycle>
        requires std::same_as<L, IEntityLifecycle>
    [[nodiscard]] auto EntityLifecycle() noexcept -> L* {
        return Borrow<L>();
    }
    template <typename R = IServiceRegistry>
        requires std::same_as<R, IServiceRegistry>
    [[nodiscard]] auto Services() noexcept -> R* {
        return Borrow<R>();
    }
    template <typename S = ISystemScheduler>
        requires std::same_as<S, ISystemScheduler>
    [[nodiscard]] auto Scheduler() noexcept -> S* {
        return Borrow<S>();
    }
    template <typename T = ITaskSystem>
        requires std::same_as<T, ITaskSystem>
    [[nodiscard]] auto Tasks() noexcept -> T* {
        return Borrow<T>();
    }
    template <typename E = IEventBus>
        requires std::same_as<E, IEventBus>
    [[nodiscard]] auto Events() noexcept -> E* {
        return Borrow<E>();
    }
    [[nodiscard]] virtual LogicWorldInfo   GetInfo() const noexcept = 0;
    // Advance the simulation by `dt` (> 0, finite): swap event buffers, run
    // PrePhysics, fixed-step physics (with character motor, impulse commit,
    // FixedStep graph, and Jolt substep), UpdateGraph (interpolation,
    // articulation, transforms, lifespans, and registered Update systems),
    // main ECB playback, SceneCleanup, and transform history update.
    virtual COM::Result<void> Advance(float dt) noexcept = 0;
    virtual void         Flush() noexcept           = 0;
    virtual void         Clear() noexcept           = 0;

  protected:
    ~ILogicWorld() = default;
};

static_assert(COM::AuditInterfaceABI<ILogicWorld>(), "ILogicWorld violates the COM ABI rules.");

} // namespace ZHLN
