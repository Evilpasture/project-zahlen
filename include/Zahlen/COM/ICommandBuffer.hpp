// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/COM/ICommandBuffer.hpp
//
// Per-node deferred ECS structural command buffer provided to scheduled COM
// systems via System::RunContext::commands. Commands recorded during parallel
// graph execution are buffered per node without lock contention and replayed
// sequentially on the main thread when the graph finishes, honoring component
// retirement policies and deferred Despawn (SceneCleanup / IEntityLifecycle).
//
// Borrowed lifetime: only valid for the duration of the system callback that
// received it. Do not retain across callbacks or frames.

#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/Core/COM/Contract.hpp>
#include <Zahlen/Core/COM/IObject.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <Zahlen/Core/COM/Types.hpp>
#include <Zahlen/Core/Reflection/CanonicalName.hpp>
#include <Zahlen/Core/Reflection/LayoutHash.hpp>
#include <Zahlen/ECS/Entity.hpp>
#include <cstdint>

namespace ZHLN {

struct ICommandBuffer: COM::IObject {
    // Same key contract as IEntities: Despawn, Attach, and Detach accept
    // the null key (and, at playback, dead keys) as quiet no-ops. Attach
    // on the null key returns Success without recording a command.
    // Reserves a temporary placeholder Entity valid for subsequent Attach,
    // Detach, and Despawn calls on this same command buffer before playback.
    [[nodiscard]] virtual Entity CreateEntity() noexcept = 0;

    // Schedules entity destruction (deferred through MarkPendingDestroy so
    // SceneCleanup and IEntityLifecycle run cleanly).
    virtual void Despawn(Entity entity) noexcept = 0;

    // Copies `size` bytes from `payload` and schedules Attach on `entity`
    // during playback. Rejects null payload, empty typeName, zero size/hash, or
    // non-power-of-two alignment.
    [[nodiscard]] virtual COM::Result<void>
        Attach(Entity entity, COM::StringView typeName, uint32_t size, uint32_t alignment, uint64_t layoutHash, const void* payload) noexcept = 0;

    // Schedules Detach for `typeName` on `entity` during playback.
    virtual void Detach(Entity entity, COM::StringView typeName) noexcept = 0;

    // --- Consumer-TU typed ergonomics ---------------------------------------

    template <FixedComponent T>
    auto Attach(Entity entity, const T& component) noexcept -> COM::Result<void> {
        return Attach(
            entity, Reflect::CanonicalTypeName<T>(), static_cast<uint32_t>(sizeof(T)), static_cast<uint32_t>(alignof(T)), Reflect::LayoutHash<T>(), &component
        );
    }

    template <FixedComponent T>
    void Detach(Entity entity) noexcept {
        Detach(entity, Reflect::CanonicalTypeName<T>());
    }

    template <FixedComponent... Ts>
    auto Spawn(const Ts&... components) noexcept -> Entity {
        const Entity entity = CreateEntity();
        if (entity == Entity {}) {
            return {};
        }
        if (!(Attach<Ts>(entity, components).HasValue() && ...)) {
            Despawn(entity);
            return {};
        }
        return entity;
    }

  protected:
    ~ICommandBuffer() = default;
};

static_assert(COM::AuditInterfaceABI<ICommandBuffer>(), "ICommandBuffer violates the COM ABI rules.");

} // namespace ZHLN
