// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/ILogger.hpp>
#include <Zahlen/COM/ILogicWorld.hpp>
#include <Zahlen/COM/ISimulation.hpp>
#include <Zahlen/COM/LoggerTypes.hpp>
#include <Zahlen/Config.hpp>
#include <Zahlen/Core/COM/ArrayView.hpp>
#include <Zahlen/Core/COM/Contract.hpp>
#include <Zahlen/Core/COM/Ref.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <Zahlen/ECS/Entity.hpp>
#include <Zahlen/Physics/PhysicsIDs.hpp>
#include <Zahlen/Physics/PhysicsValues.hpp>

namespace ZHLN {

// Root creation contract: covers only ILogicWorld and ILogger/ILoggerHub.
// IEntities and ISimulation closures are verified per caller via Borrow.
[[nodiscard]] consteval auto LogicWorldContractHash() noexcept -> uint64_t {
    return COM::CombinedContractHash<
        ILogicWorld,
        ILogger,
        ILoggerHub>();
}

namespace COM {

// Accepts PhysicsConfig in `configChain` (or nullptr for defaults) plus an
// optional caller-owned ILogger* service. Kept in ZHLN::COM for stable DSO
// version-script exports.
ZHLN_API auto CreateLogicWorldRaw(
    const ChainInNode* configChain  = nullptr,
    ILogger*           logger       = nullptr,
    uint64_t           contractHash = LogicWorldContractHash()
) noexcept -> COM::Result<ILogicWorld*>;
static_assert(AuditFunctionABI<&CreateLogicWorldRaw>(), "CreateLogicWorldRaw violates the COM ABI rules.");

} // namespace COM

[[nodiscard]] inline auto CreateLogicWorld(
    const COM::ChainInNode* configChain = nullptr,
    ILogger*                logger      = nullptr
) noexcept -> std::expected<COM::Ref<ILogicWorld>, COM::Error> {
    auto created = COM::CreateLogicWorldRaw(configChain, logger);
    if (!created.HasValue())
        return std::unexpected(created.Error());
    return COM::Ref<ILogicWorld>::Adopt(created.Value());
}

} // namespace ZHLN
