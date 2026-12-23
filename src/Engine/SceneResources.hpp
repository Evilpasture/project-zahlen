// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <Zahlen/Engine/SceneResources.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <ECS/ECS.hpp>
#include <Engine/Engine.hpp>
#include <span>
#include <type_traits>
#include <utility>

namespace ZHLN {
struct Skeleton;
namespace Physics {
struct RagdollPartParams;
} // namespace Physics
} // namespace ZHLN

namespace ZHLN::SceneResources {

// Typed, explicit ownership operations for the components that hold external
// handles. These release the old resource before the registry erases or
// replaces its component; raw Registry::Remove/Add and ECB::AddComponent
// do not do so.
void Release(PhysicsContext& physics, Components::StaticBodyComponent& component);
void Release(PhysicsContext& physics, Components::KinematicBodyComponent& component);
void Release(PhysicsContext& physics, Components::DynamicBodyComponent& component);
void Release(PhysicsContext& physics, Components::CharacterBodyComponent& component);
void Release(PhysicsContext& physics, Components::SensorComponent& component);
void Release(PhysicsContext& physics, Components::RagdollComponent& component);
void Release(AudioContext& audio, Components::AudioSourceComponent& component);

void Release(World& world, Components::StaticBodyComponent& component);
void Release(World& world, Components::KinematicBodyComponent& component);
void Release(World& world, Components::DynamicBodyComponent& component);
void Release(World& world, Components::CharacterBodyComponent& component);
void Release(World& world, Components::SensorComponent& component);
void Release(World& world, Components::RagdollComponent& component);

void Release(Engine& engine, Components::StaticBodyComponent& component);
void Release(Engine& engine, Components::KinematicBodyComponent& component);
void Release(Engine& engine, Components::DynamicBodyComponent& component);
void Release(Engine& engine, Components::CharacterBodyComponent& component);
void Release(Engine& engine, Components::SensorComponent& component);
void Release(Engine& engine, Components::RagdollComponent& component);
void Release(Engine& engine, Components::AudioSourceComponent& component);
void Retain(Engine& engine, const Components::MeshComponent& component) noexcept;
void Release(Engine& engine, Components::MeshComponent& component);
void Retain(Engine& engine, const Components::SkeletalMeshComponent& component) noexcept;
void Release(Engine& engine, Components::SkeletalMeshComponent& component);

[[nodiscard]] bool AttachRagdoll(
    Entity rootEntity, ECS::Registry& reg, PhysicsContext& pc, const Skeleton& skeleton,
    std::span<const Physics::RagdollPartParams> authoredParts, uint32_t jointOffset
);
// MorphTargetComponent deltas are allocated once per prefab primitive and shared
// across every spawned instance; they are retired by AssetManager on cache clear
// or same-device GPU resource replacement rather than per-entity despawn/detach.

// Engine-owned scenes go through Engine::Entities(), whose Attach/Detach call
// the overloads above with the engine as the release owner. There is no
// Engine& overload here: a public header must not reach the internal registry
// seam, and routing replacement through this namespace's Release is the only
// way a Jolt body, audio voice or GPU buffer cannot be orphaned.

// Standalone Registry scenes can use the same explicit operations when they
// own their PhysicsContext or Context independently of an Engine.
template <typename T, typename Owner>
    requires requires(Owner& owner, T& component) { Release(owner, component); }
auto Detach(Owner& owner, ECS::Registry& registry, Entity entity) -> bool {
    if (auto component = registry.Get<T>(entity)) {
        Release(owner, *component);
        registry.Remove<T>(entity);
        return true;
    }
    return false;
}

template <typename T, typename Owner>
    requires requires(Owner& owner, T& component) { Release(owner, component); }
auto Attach(Owner& owner, ECS::Registry& registry, Entity entity, T component) -> T& {
    Detach<T>(owner, registry, entity);
    return registry.Add(entity, std::move(component));
}

} // namespace ZHLN::SceneResources
