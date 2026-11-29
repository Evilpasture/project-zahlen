// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/IErrorRegistry.hpp>
#include <Zahlen/COM/ILogger.hpp>
#include <Zahlen/COM/ISimulation.hpp>
#include <Zahlen/Config.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <type_traits>
namespace ZHLN::COM {
struct LogicWorldInfo {
    PhysicsConfig physics {};
    uint32_t      activePhysicsBodies = 0;
};
static_assert(std::is_standard_layout_v<LogicWorldInfo> && std::is_trivially_copyable_v<LogicWorldInfo>);
// A renderer/window/audio-free engine-owned runtime. Capabilities are borrowed
// from this reference-counted owner, or Query/Ref::As may retain them separately.
// One host thread drives it. No registry, World or Jolt object crosses COM.
struct ILogicWorld: IObject {
    [[nodiscard]] virtual ILogger*               Logger() noexcept          = 0;
    [[nodiscard]] virtual IErrorRegistry*        Errors() noexcept          = 0;
    [[nodiscard]] virtual IEntities*             Entities() noexcept        = 0;
    [[nodiscard]] virtual ISimulation*           Simulation() noexcept      = 0;
    [[nodiscard]] virtual Result<LogicWorldInfo> GetInfo() const noexcept   = 0;
    // Flush deferred hierarchy destruction, step physics once. No fixed clock,
    // ECS transform sync, graphics, event polling or input evaluation is hidden.
    virtual Result<void> Advance(float dt) noexcept = 0;
    virtual void         Flush() noexcept           = 0;
    virtual void         Clear() noexcept           = 0;

  protected:
    ~ILogicWorld() = default;
};

static_assert(AuditInterfaceABI<ILogicWorld>(), "ILogicWorld violates the COM ABI rules.");

} // namespace ZHLN::COM
