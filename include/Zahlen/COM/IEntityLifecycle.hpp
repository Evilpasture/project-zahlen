// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/COM/IEntityLifecycle.hpp
//
// Optional queryable capability on IEngine notifying external subsystems and
// plugins before ECS entity destruction or full scene clear strips components.
//
// Callback contract:
//   * When `clearAll == true`, SceneCleanupSystem::ClearAll is tearing down the
//     entire registry without tagging every entity with PendingDestroy.
//     `pendingDestroy` is always empty in that case: listeners MUST retire ALL
//     tracked bindings unconditionally and ignore `pendingDestroy`.
//   * When `clearAll == false`, `pendingDestroy` holds the full
//     hierarchy-expanded set of entities about to be destroyed, with components
//     still intact and readable.
//   * Non-trigger note: this callback runs on Despawn (ProcessPendingDestroy)
//     and ClearScene ONLY -- NOT on entities->Detach<T>(e) or in-place
//     component overwrites. Callers mutating resource handles manually must
//     retain/release them explicitly.
//   * Mirrors IGraphicsDevice::AddDeviceLostCallback: null callbacks fail with
//     Error::NullArgument; unknown or zero tokens are no-ops; registrations
//     added during notification wait until the next cleanup event; removals
//     take effect immediately before any later callback runs.

#include <Zahlen/Core/COM/IObject.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <Zahlen/Core/COM/Types.hpp>
#include <Zahlen/ECS/Entity.hpp>

#include <cstdint>

namespace ZHLN {

using EntityCleanupCallback = void (*)(void* userdata, COM::Span<const Entity> pendingDestroy, bool clearAll) noexcept;

struct IEntityLifecycle : COM::IObject {
    [[nodiscard]] virtual COM::Result<uint64_t> AddCleanupCallback(
        EntityCleanupCallback callback,
        void*                 userdata
    ) noexcept = 0;

    virtual void RemoveCleanupCallback(uint64_t token) noexcept = 0;

  protected:
    ~IEntityLifecycle() = default;
};

static_assert(COM::AuditInterfaceABI<IEntityLifecycle>(), "IEntityLifecycle violates the COM ABI rules.");

} // namespace ZHLN
