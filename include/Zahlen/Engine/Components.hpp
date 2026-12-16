// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// The scene's component vocabulary.
//
// ECS/ ships mechanics -- Entity, Registry, SparseSet, Query -- and knows nothing
// about lights, bodies or audio. The components those systems operate on are
// scene vocabulary, and they split by the domain that owns their invariants:
// Physics/PhysicsComponents.hpp, Render/RenderComponents.hpp,
// Audio/AudioComponents.hpp. This header aggregates them, so a system or a suite
// that spans domains still has one include, and holds the components that belong
// to no single subsystem -- transform, naming, hierarchy, tags, motor state.

#include <Zahlen/Audio/AudioComponents.hpp>
#include <Zahlen/Core/String.hpp>
#include <Zahlen/ECS/Entity.hpp>
#include <Zahlen/Input/Input.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include <Zahlen/Math/Quat.hpp>
#include <Zahlen/Math/Transform.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/Math/Vec4.hpp>
#include <Zahlen/Physics/PhysicsComponents.hpp>
#include <Zahlen/Render/RenderComponents.hpp>
#include <Zahlen/Render/SceneValues.hpp>
#include <cstdint>
#include <type_traits>

namespace ZHLN {
struct EngineComponents {

// Engine scene destruction is two-phase: mark now, release external handles
// while the other components are still accessible, then reclaim the entity.
struct PendingDestroy {};

struct TransformComponent {
    ZHLN::FVec3 position = {};
    ZHLN::Quat rotation = ZHLN::Quat::Identity();
    ZHLN::FVec3 scale    = {1.0f, 1.0f, 1.0f};

    [[nodiscard]] Mat4x4 GetLocalMatrix() const noexcept {
        return ComposeTransform(position, rotation, scale);
    }

    [[nodiscard]] Mat4x4 GetMatrix() const noexcept {
        return GetLocalMatrix();
    }
};

struct WorldTransformComponent {
    ZHLN::Mat4x4 world    = ZHLN::Mat4x4::Identity();
    ZHLN::Mat4x4 previous = ZHLN::Mat4x4::Identity();
};

struct NameComponent {
    ZHLN::String64 name;
};

struct HierarchyComponent {
    Entity parent {};
};

struct SceneSourceComponent {
    Scene::ShapeKind shape = Scene::ShapeKind::Box;
    ZHLN::String256  source;
    ZHLN::FVec3     halfExtents           = {0.5f, 0.5f, 0.5f};
    float            extent                = 10.0f;
    bool             emissiveVirtualLights = false;
};

struct SceneLightTagComponent {};

// Owned by the scene's environment reconciliation system. Never saved as
// an authored light; it is recreated from prepared environment metadata.
struct EnvironmentSunTagComponent {};

struct PlayerTagComponent {};

struct MainCameraTagComponent {};

struct SunTagComponent {};

// Host supplies world-space horizontal velocity and one-shot vertical jump
// speed. Input mapping, sprint, gait selection and facing remain host policy.
struct CharacterMotorComponent {
    FVec3 desiredVelocity = {};
    float acceleration    = 25.0f;
    float deceleration    = 30.0f;
    float gravity         = 32.0f;
    float jumpSpeed       = 0.0f;
    bool  jumpRequested   = false;
    Quat  desiredFacing   = Quat::Identity();
    bool  driveFacing     = false;
};

struct CharacterMotorStateComponent {
    Quat  previousFacing = Quat::Identity();
    Quat  facing         = Quat::Identity();
    FVec3 velocity       = {};
    bool  grounded       = false;
};

struct PlayerSeatComponent {
    PlayerSeat seat = kPrimarySeat;
};
static_assert(std::is_trivially_copyable_v<PlayerSeatComponent>);

// Auto-despawn timer driven by TickLifespans during System::Stage::Update.
// When `remaining` reaches zero the entity is queued for deferred destruction
// through the stage's EntityCommandBuffer (so SceneCleanup releases physics,
// audio, and resource-cache leases). When `fadeLight` is true and the entity
// also carries a LightComponent, its intensity decays linearly to zero over
// the remaining lifetime.
struct LifespanComponent {
    float remaining = 1.0f;
    float total     = 1.0f;
    bool  fadeLight = false;
};
static_assert(std::is_standard_layout_v<LifespanComponent> && std::is_trivially_copyable_v<LifespanComponent>);

};

// The scene vocabulary as one name. Components are declared by the domain that
// owns their invariants, but ~everything that touches a scene wants "the set of
// components", spelled Components::Something. Inheriting the four domain structs
// gives that spelling without a second declaration of any component, and it keeps
// `Components` a class type -- Reflect::ForEachNestedType walks nested types of a
// class, and a namespace cannot be walked.
struct Components: PhysicsComponents, RenderComponents, AudioComponents, EngineComponents {};

} // namespace ZHLN
