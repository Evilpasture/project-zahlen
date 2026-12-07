// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "EngineCOM.hpp"

#include <Zahlen/Engine/ComponentWalk.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <ecs/ECS.hpp>
#include <engine/PublishedComponents.hpp>
#include <engine/SceneResources.hpp>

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
        Components::AudioSourceComponent,
        Components::SkeletalMeshComponent>(registry, engine);
}

// ------------------------------------------------------- IEntityLifecycle
Result<uint64_t> EngineCOM::AddCleanupCallback(EntityCleanupCallback callback, void* userdata) noexcept {
    if (callback == nullptr) return Error::NullArgument;
    if (!m_cleanupListeners) {
        m_cleanupListeners = std::make_shared<EntityCleanupListeners>();
        std::weak_ptr<EntityCleanupListeners> weak = m_cleanupListeners;
        m_engine->AddEntityCleanupListener([weak](std::span<const Entity> pendingDestroy, bool clearAll) {
            if (auto state = weak.lock()) {
                const Span<const Entity> wireSpan = clearAll
                    ? Span<const Entity> {}
                    : Span<const Entity>(pendingDestroy.data(), pendingDestroy.size());
                const auto snapshot = state->entries;
                for (const auto& entry: snapshot) {
                    const auto live = std::ranges::find(state->entries, entry.token, &EntityCleanupEntry::token);
                    if (live != state->entries.end()) {
                        // Copy before invoking: callbacks may add/remove
                        // entries and reallocate the live vector.
                        const auto call = *live;
                        call.callback(call.userdata, wireSpan, clearAll);
                    }
                }
            }
        });
    }
    auto& state = *m_cleanupListeners;
    if (state.nextToken == 0) return Error::InvalidArgument;
    const uint64_t token = state.nextToken++;
    state.entries.push_back({token, callback, userdata});
    return token;
}

void EngineCOM::RemoveCleanupCallback(uint64_t token) noexcept {
    if (token == 0 || !m_cleanupListeners) return;
    std::erase_if(m_cleanupListeners->entries, [token](const auto& entry) { return entry.token == token; });
}

// -------------------------------------------------------------- IEntities
Entity EngineCOM::CreateEntity() noexcept {
    return m_engine->Registry().Create();
}

void EngineCOM::Despawn(Entity entity) noexcept {
    DespawnEntity(*m_engine, entity);
}

bool EngineCOM::IsAlive(Entity entity) const noexcept {
    return m_engine->Registry().IsAlive(entity);
}

bool EngineCOM::IsEngineComponent(StringView typeName) const noexcept {
    return m_engine->Registry().IsPublishedComponent(SafeView(typeName));
}

void* EngineCOM::Attach(Entity entity, StringView typeName, uint32_t size, uint32_t alignment,
 uint64_t layoutHash) noexcept {
    return m_engine->Registry().AttachRaw(entity, SafeView(typeName), size, alignment, layoutHash);
}

bool EngineCOM::Detach(Entity entity, StringView typeName) noexcept {
    return m_engine->Registry().DetachRaw(entity, SafeView(typeName));
}

void* EngineCOM::Get(Entity entity, StringView typeName) const noexcept {
    return m_engine->Registry().GetRaw(entity, SafeView(typeName));
}

IArrayView<Entity>* EngineCOM::ListEntitiesWith(StringView typeName) const noexcept {
    const std::span<const Entity> matching = m_engine->Registry().EntitiesWithRaw(SafeView(typeName));
    return MakeArrayViewCopy<Entity>(matching);
}

Result<ComponentSlice> EngineCOM::Slice(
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
