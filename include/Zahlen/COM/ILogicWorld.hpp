// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/ILogger.hpp>
#include <Zahlen/COM/ISimulation.hpp>
#include <Zahlen/Config.hpp>
#include <Zahlen/Core/COM/Contract.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <cstdint>
#include <type_traits>
namespace ZHLN {

struct LogicWorldInfo {
    PhysicsConfig physics {};
    uint32_t      activePhysicsBodies = 0;
};
static_assert(std::is_standard_layout_v<LogicWorldInfo> && std::is_trivially_copyable_v<LogicWorldInfo>);
// A renderer/window/audio-free engine-owned runtime. Capabilities are borrowed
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
    [[nodiscard]] virtual LogicWorldInfo   GetInfo() const noexcept = 0;
    // Flush deferred hierarchy destruction, step physics once. No fixed clock,
    // ECS transform sync, graphics, event polling or input evaluation is hidden.
    virtual COM::Result<void> Advance(float dt) noexcept = 0;
    virtual void         Flush() noexcept           = 0;
    virtual void         Clear() noexcept           = 0;

  protected:
    ~ILogicWorld() = default;
};

static_assert(COM::AuditInterfaceABI<ILogicWorld>(), "ILogicWorld violates the COM ABI rules.");

} // namespace ZHLN
