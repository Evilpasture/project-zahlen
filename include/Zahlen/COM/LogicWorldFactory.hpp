// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/IErrorRegistry.hpp>
#include <Zahlen/COM/ILogger.hpp>
#include <Zahlen/COM/ILogicWorld.hpp>
#include <Zahlen/COM/ISimulation.hpp>
#include <Zahlen/COM/ErrorTypes.hpp>
#include <Zahlen/COM/LoggerTypes.hpp>
#include <Zahlen/Config.hpp>
#include <Zahlen/Core/COM/ArrayView.hpp>
#include <Zahlen/Core/COM/Contract.hpp>
#include <Zahlen/Core/COM/Ref.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <Zahlen/ECS/Entity.hpp>
#include <Zahlen/Physics/PhysicsIDs.hpp>
#include <Zahlen/Physics/PhysicsValues.hpp>
namespace ZHLN::COM {
[[nodiscard]] consteval auto LogicWorldContractHash() noexcept -> uint64_t {
    return CombinedContractHash<
        ILogicWorld,
        IEntities,
        ISimulation,
        ILogger,
        ILoggerHub,
        IErrorRegistry,
        IArrayView<Entity>,
        IArrayView<Physics::BodyID>,
        IArrayView<Physics::ContactEvent>,
        IArrayView<TriggerEvent>>();
}
// Accepts PhysicsConfig in `configChain` (or nullptr for defaults) plus
// optional caller-owned ILogger* and IErrorRegistry* services. Acquires Jolt
// registration through the engine runtime, but never initializes a window, GPU
// or audio.
ZHLN_API auto CreateLogicWorldRaw(
    const ChainInNode* configChain  = nullptr,
    ILogger*           logger       = nullptr,
    IErrorRegistry*    errors       = nullptr,
    uint64_t           contractHash = LogicWorldContractHash()
) noexcept -> Result<ILogicWorld*>;
static_assert(AuditFunctionABI<&CreateLogicWorldRaw>(), "CreateLogicWorldRaw violates the COM ABI rules.");
[[nodiscard]] inline auto CreateLogicWorld(
    const ChainInNode* configChain = nullptr,
    ILogger*           logger      = nullptr,
    IErrorRegistry*    errors      = nullptr
) noexcept -> std::expected<Ref<ILogicWorld>, ErrorCode> {
    auto created = CreateLogicWorldRaw(configChain, logger, errors);
    if (!created.HasValue())
        return std::unexpected(created.error);
    return Ref<ILogicWorld>::Adopt(created.value);
}
} // namespace ZHLN::COM
