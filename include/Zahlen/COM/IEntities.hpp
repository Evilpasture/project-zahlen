// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/COM/IEntities.hpp
//
// The ECS seam. A virtual function cannot be a template, so the vtable carries
// one unified set of type-erased operations keyed on a component's canonical
// qualified name (whose 64-bit FNV-1a hash matches Reflect::TypeKey<T>()), and
// the typed API is rebuilt from inline templates that compile in the consumer's
// own translation unit. Nothing about a consumer-defined component type needs
// to be known inside the library.
//
// Published engine components route to the engine's own typed SparseSets after
// verifying size, alignment, and non-zero recursive leaf LayoutHash, and run
// SceneResources retirement hooks on replacement and detach. Unpublished native
// engine components and short-name aliases are refused. Consumer-defined types
// auto-register dynamic raw byte storage on first Attach.

#include <Zahlen/COM/IEntityLifecycle.hpp>
#include <Zahlen/COM/Types.hpp>
#include <Zahlen/Core/COM/ArrayView.hpp>
#include <Zahlen/Core/COM/Contract.hpp>
#include <Zahlen/Core/COM/IObject.hpp>
#include <Zahlen/Core/COM/Ref.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <Zahlen/Core/Reflection/CanonicalName.hpp>
#include <Zahlen/Core/Reflection/Class.hpp>
#include <Zahlen/Core/Reflection/LayoutHash.hpp>
#include <Zahlen/ECS/ComponentSlice.hpp>

#include <cstdint>
#include <expected>
#include <cstddef>
#include <new>
#include <type_traits>
#include <vector>

namespace ZHLN {

template <typename T>
concept FixedComponent = std::is_standard_layout_v<T> && std::is_trivially_copyable_v<T>;

// Borrowed dense storage + sparse lookup table view shared directly with
// internal ECS queries (<Zahlen/ECS/ComponentSlice.hpp>). Valid only inside a
// scheduled system invocation or until the next structural ECS mutation.
using ComponentSlice = ECS::ComponentSlice;

struct IEntities : COM::IObject {
    // Mutation contract: Despawn, Attach, and Detach accept invalid or
    // dead entities as quiet, deterministic no-ops (no assertion, no
    // logging). Queries are equally key-safe: Get, Patch, Has, and Unique
    // accept any key -- null, dead, or never issued -- and simply return
    // nullptr / false. UniqueEntity returns the null key when no entity
    // matches; a non-null result is alive by construction. Callers chain
    // mutations and queries unconditionally and never check a key before
    // passing it along; ask IsAlive only when liveness itself is the
    // question being answered.
    [[nodiscard]] virtual Entity CreateEntity() noexcept = 0;
    virtual void                 Despawn(Entity entity) noexcept = 0;
    [[nodiscard]] virtual bool   IsAlive(Entity entity) const noexcept = 0;

    // Reports whether `typeName` names a published engine component in typed
    // storage (false for unpublished native engine types and consumer dynamic
    // components).
    [[nodiscard]] virtual bool IsEngineComponent(COM::StringView typeName) const noexcept = 0;

    // Unified raw component seam keyed on canonical `typeName` (hashed with
    // Hash64 to match Reflect::TypeKey<T>()).
    // - Published engine components require exact size, alignment, and non-zero
    //   layoutHash, route to typed SparseSets, and run retirement hooks before
    //   overwrite or detach.
    // - Unpublished native engine components and short-name aliases are refused.
    // - Consumer-defined components auto-register dynamic byte storage on first
    //   attach and validate size, alignment, and layoutHash on later attaches.
    [[nodiscard]] virtual void* Attach(Entity entity, COM::StringView typeName, uint32_t size, uint32_t alignment,
                                          uint64_t layoutHash) noexcept = 0;
    // Atomic attach-with-value: executes (retain new -> release old) on overwrite
    // and retain new on insert so downward pool refcounts never transiently hit 0.
    [[nodiscard]] virtual void* AttachValue(Entity entity, COM::StringView typeName, const void* value, uint32_t size,
                                               uint32_t alignment, uint64_t layoutHash) noexcept = 0;
    virtual bool                Detach(Entity entity, COM::StringView typeName) noexcept = 0;
    [[nodiscard]] virtual void* Get(Entity entity, COM::StringView typeName) const noexcept = 0;

    // Returns a refcounted view over all entities owning `typeName` (published
    // engine component or dynamic consumer component). Empty component pools
    // return a static zero-allocation view.
    [[nodiscard]] virtual COM::IArrayView<Entity>* ListEntitiesWith(COM::StringView typeName) const noexcept = 0;

    // Borrows a contiguous dense/sparse ComponentSlice for `typeName` after
    // verifying `size`, `alignment`, and non-zero `layoutHash`.
    // - Unknown (never-attached) consumer component pools return an empty valid
    //   slice (`count == 0`, `stride == size`).
    // - Unpublished native engine components and short-name aliases fail with
    //   Error::InvalidArgument; schema drift fails with Error::LayoutMismatch.
    // - Requesting `writable == true` on a read-only published resource-owning
    //   component fails with Error::InvalidArgument.
    [[nodiscard]] virtual COM::Result<ComponentSlice> Slice(
        COM::StringView typeName,
        uint32_t   size,
        uint32_t   alignment,
        uint64_t   layoutHash,
        bool       writable
    ) const noexcept = 0;

    // Compiled in the consumer's TU; not part of the vtable. The audit ignores
    // templates, and these never cross the boundary as symbols.
    template <typename T>
        requires FixedComponent<std::remove_const_t<T>>
    [[nodiscard]] auto Slice() const noexcept -> COM::Result<ComponentSlice> {
        using Raw = std::remove_const_t<T>;
        return Slice(ComponentName<Raw>(), sizeof(Raw), alignof(Raw), Reflect::LayoutHash<Raw>(), !std::is_const_v<T>);
    }

    template <FixedComponent T>
    auto Attach(Entity entity, const T& component) noexcept -> T* {
        void* storage = AttachValue(entity, ComponentName<T>(), &component, sizeof(T), alignof(T), Reflect::LayoutHash<T>());
        return static_cast<T*>(storage);
    }

    template <FixedComponent T>
    [[nodiscard]] auto Get(Entity entity) const noexcept -> T* {
        return static_cast<T*>(Get(entity, ComponentName<T>()));
    }

    template <FixedComponent T>
    auto Detach(Entity entity) noexcept -> bool {
        return Detach(entity, ComponentName<T>());
    }

    [[nodiscard]] auto EntitiesWithView(COM::StringView typeName) const noexcept -> COM::Ref<COM::IArrayView<Entity>> {
        return COM::AdoptArrayView<Entity>(ListEntitiesWith(typeName));
    }

    template <FixedComponent T>
    [[nodiscard]] auto EntitiesWithView() const noexcept -> COM::Ref<COM::IArrayView<Entity>> {
        return EntitiesWithView(ComponentName<T>());
    }

    [[nodiscard]] auto EntitiesWith(COM::StringView typeName) const -> std::vector<Entity> {
        return COM::CollectArrayView<Entity>(ListEntitiesWith(typeName));
    }

    template <FixedComponent T>
    [[nodiscard]] auto EntitiesWith() const -> std::vector<Entity> {
        return EntitiesWith(ComponentName<T>());
    }

    // Returns the sole entity carrying `typeName`, or Entity {} when zero or
    // multiple entities own it.
    [[nodiscard]] auto UniqueEntity(COM::StringView typeName) const noexcept -> Entity {
        const COM::Ref<COM::IArrayView<Entity>> adopted = COM::AdoptArrayView<Entity>(ListEntitiesWith(typeName));
        const COM::Span<const Entity>           items   = adopted->Items();
        if (items.size != 1) return {};
        return items[0];
    }

    template <FixedComponent T>
    [[nodiscard]] auto UniqueEntity() const noexcept -> Entity {
        return UniqueEntity(ComponentName<T>());
    }

    // The qualified name, so two components called Transform in different
    // namespaces are different families.
    template <typename T>
    [[nodiscard]] static consteval auto ComponentName() noexcept -> COM::StringView {
        return Reflect::CanonicalTypeName<T>();
    }

    template <FixedComponent T>
    [[nodiscard]] auto Unique() const noexcept -> T* {
        return Get<T>(UniqueEntity<T>());
    }
    // Copies the existing component, applies `patch`, and commits via
    // AttachValue so published resource-owning components execute symmetric
    // (Retain new -> Release old) hooks atomically.
    template <FixedComponent T, typename Fn>
    auto Patch(Entity entity, Fn&& patch) noexcept -> bool {
        const T* existing = Get<T>(entity);
        if (existing == nullptr) return false;
        T next = *existing;
        patch(next);
        return AttachValue(entity, ComponentName<T>(), &next, sizeof(T), alignof(T), Reflect::LayoutHash<T>()) != nullptr;
    }
    template <FixedComponent T, typename Fn>
    auto PatchUnique(Fn&& patch) noexcept -> bool {
        return Patch<T>(UniqueEntity<T>(), std::forward<Fn>(patch));
    }
    template <FixedComponent... T>
    auto AttachMany(Entity entity, const T&... components) noexcept -> bool {
        return ((Attach<T>(entity, components) != nullptr) && ...);
    }
    template <FixedComponent... T>
    auto Spawn(const T&... components) noexcept -> Entity {
        const auto entity = CreateEntity();
        if (!((Attach<T>(entity, components) != nullptr) && ...)) { Despawn(entity); return {}; }
        return entity;
    }

    template <FixedComponent T>
    [[nodiscard]] auto Has(Entity entity) const noexcept -> bool {
        return Get<T>(entity) != nullptr;
    }

protected:
    ~IEntities() = default;
};

static_assert(COM::AuditInterfaceABI<IEntities>(), "IEntities violates the COM ABI rules.");

} // namespace ZHLN

namespace ZHLN::COM {

template <>
struct InterfaceContract<IEntities> {
    [[nodiscard]] static consteval auto Hash() noexcept -> uint64_t {
        return CombinedContractHash<
            IEntities,
            IEntityLifecycle,
            IArrayView<Entity>>();
    }
};

} // namespace ZHLN::COM
