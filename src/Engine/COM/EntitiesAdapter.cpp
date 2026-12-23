// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Engine.hpp"

#include <Zahlen/Engine/ComponentWalk.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <ECS/ECS.hpp>
#include <Engine/PublishedComponents.hpp>
#include <Engine/SceneResources.hpp>

#include <algorithm>
#include <memory>
#include <span>
#include <vector>

namespace ZHLN::COM {

// Publishes every nested component in ZHLN::Components on `registry` lazily
// (zero SparseSet allocations until first attach) and binds SceneResources
// retirement hooks only for the external-resource-owning components.
void PublishEngineComponents(ZHLN::Engine& engine) {
    ECS::Registry& registry = engine.Registry();
    ForEachComponent([&]<typename T>() { PublishComponent<T>(registry); });
    BindRetireHooks<
        Components::StaticBodyComponent,
        Components::KinematicBodyComponent,
        Components::DynamicBodyComponent,
        Components::CharacterBodyComponent,
        Components::SensorComponent,
        Components::RagdollComponent,
        Components::AudioSourceComponent>(registry, engine);
    BindOwnershipHooks<
        Components::MeshComponent,
        Components::SkeletalMeshComponent>(registry, engine);
}

// ------------------------------------------------------- IEntityLifecycle
Result<uint64_t> Engine::AddCleanupCallback(EntityCleanupCallback callback, void* userdata) noexcept {
    return AddEntityCleanupCallback(m_engine->GetWorld(), m_cleanupListeners, callback, userdata);
}

void Engine::RemoveCleanupCallback(uint64_t token) noexcept {
    RemoveEntityCleanupCallback(m_cleanupListeners, token);
}

// -------------------------------------------------------------- IEntities
Entity Engine::CreateEntity() noexcept {
    return m_engine->Registry().Create();
}

void Engine::Despawn(Entity entity) noexcept {
    DespawnEntity(*m_engine, entity);
}

bool Engine::IsAlive(Entity entity) const noexcept {
    return m_engine->Registry().IsAlive(entity);
}

bool Engine::IsEngineComponent(StringView typeName) const noexcept {
    return m_engine->Registry().IsPublishedComponent(SafeView(typeName));
}

void* Engine::Attach(Entity entity, StringView typeName, uint32_t size, uint32_t alignment,
 uint64_t layoutHash) noexcept {
    return m_engine->Registry().AttachRaw(entity, SafeView(typeName), size, alignment, layoutHash);
}

void* Engine::AttachValue(Entity entity, StringView typeName, const void* value, uint32_t size, uint32_t alignment,
 uint64_t layoutHash) noexcept {
    return m_engine->Registry().AttachValueRaw(entity, SafeView(typeName), value, size, alignment, layoutHash);
}

bool Engine::Detach(Entity entity, StringView typeName) noexcept {
    return m_engine->Registry().DetachRaw(entity, SafeView(typeName));
}

void* Engine::Get(Entity entity, StringView typeName) const noexcept {
    return m_engine->Registry().GetRaw(entity, SafeView(typeName));
}

IArrayView<Entity>* Engine::ListEntitiesWith(StringView typeName) const noexcept {
    const std::span<const Entity> matching = m_engine->Registry().EntitiesWithRaw(SafeView(typeName));
    return MakeArrayViewCopy<Entity>(matching);
}

Result<ComponentSlice> Engine::Slice(
    StringView typeName, uint32_t size, uint32_t alignment, uint64_t layoutHash, bool writable
) const noexcept {
    const ECS::RawSliceResult raw = m_engine->Registry().SliceRaw(SafeView(typeName), size, alignment, layoutHash, writable);
    switch (raw.status) {
        case ECS::RawSlotStatus::Ok:
            return raw.slice;
        case ECS::RawSlotStatus::LayoutMismatch:
            return Error::LayoutMismatch;
        case ECS::RawSlotStatus::NotAccessible:
        case ECS::RawSlotStatus::InvalidArgument:
        default:
            return Error::InvalidArgument;
    }
}

} // namespace ZHLN::COM
