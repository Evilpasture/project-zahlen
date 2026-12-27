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
#include <Zahlen/Core/COM/Ref.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <Zahlen/ECS/Entity.hpp>
#include <Zahlen/Physics/IDs.hpp>
#include <Zahlen/Physics/Values.hpp>

namespace ZHLN {

namespace COM {

// Accepts PhysicsConfig in `configChain` (or nullptr for defaults) plus an
// optional caller-owned ILogger* service. Kept in ZHLN::COM so the version
// script can name it, with no default arguments for the same reason as
// CreateEngine. The caller's own ILogicWorld is identified by the interface IDs
// it hands out through ICapabilityHost::Borrow, not by anything hashed here.
// Named explicitly, as ZHLN::COM::CreateLogicWorld(...). The owning
// std::expected spelling that most callers want is ZHLN::CreateLogicWorld,
// declared below.
ZHLN_API auto CreateLogicWorld(
    const ChainInNode* configChain,
    ILogger*           logger
) noexcept -> COM::Result<ILogicWorld*>;
static_assert(AuditFunctionABI<&CreateLogicWorld>(), "CreateLogicWorld violates the COM ABI rules.");

} // namespace COM

// A function object for the same reason as ZHLN::CreateEngine: ordinary
// unqualified lookup finding a variable suppresses argument-dependent lookup, so
// CreateLogicWorld(COM::InChain(cfg)) keeps resolving here instead of colliding
// with the exported ZHLN::COM::CreateLogicWorld that differs from it only in
// return type.
struct CreateLogicWorldOwned {
    [[nodiscard]] auto operator()(
        const COM::ChainInNode* configChain = nullptr,
        ILogger*                logger      = nullptr
    ) const noexcept -> std::expected<COM::Ref<ILogicWorld>, COM::Error> {
        auto created = COM::CreateLogicWorld(configChain, logger);
        if (!created.HasValue())
            return std::unexpected(created.Error());
        // The world came out of the shared library, so its static type is a
        // claim until its own QueryInterface confirms it.
        COM::Ref<ILogicWorld> world = COM::VerifyAndAdopt(created.Value());
        if (!world)
            return std::unexpected(COM::Error::LayoutMismatch);
        return world;
    }
};
inline constexpr CreateLogicWorldOwned CreateLogicWorld {};

} // namespace ZHLN
