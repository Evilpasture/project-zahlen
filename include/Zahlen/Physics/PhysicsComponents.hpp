// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Physics-owned scene components.
//
// A component lives in the domain that maintains its invariants: bodies,
// joints, sensors and the ragdoll command queue are Jolt handles and body ids,
// and only the physics step knows when they may be replaced. RagdollState sits
// here rather than in Engine/Components.hpp for the same reason -- it is the
// simulation's own enum, not a scene-vocabulary word.

#include <Zahlen/Asset/AssetID.hpp>
#include <Zahlen/ECS/Entity.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include <Zahlen/Math/Quat.hpp>
#include <Zahlen/Math/Transform.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/Math/Vec4.hpp>
#include <Zahlen/Physics/PhysicsIDs.hpp>
#include <Zahlen/Physics/PhysicsValues.hpp>
#include <cstdint>
#include <type_traits>

namespace ZHLN {

// The ragdoll's blend phase. PartialBlend is the window in which physics drives
// the bones while animation still contributes.
enum class RagdollState : uint8_t { Inactive, Kinematic, PartialBlend, Dynamic };

struct PhysicsComponents {

struct StaticBodyComponent {
    Physics::StaticBodyID bodyID {};
};

struct KinematicBodyComponent {
    Physics::KinematicBodyID bodyID {};
};

struct DynamicBodyComponent {
    Physics::DynamicBodyID bodyID {};
};

struct CharacterBodyComponent {
    Physics::CharacterID bodyID {};
};

// Non-solid trigger/sensor volume owner. Retired through SceneResources
// on Detach or Despawn identically to solid rigid-body components.
struct SensorComponent {
    Physics::BodyID bodyID {};
};

struct ImpulseCommand {
    ZHLN::FVec3 linear = {};
};

struct RagdollHitReactionCommand {
    uint32_t jointIndex = 0;
    float    weight     = 0.8f;
    float    stiffness  = 0.2f;
    float    decayRate  = 2.0f;
};

struct RagdollImpulseCommand {
    uint32_t     jointIndex = 0;
    ZHLN::FVec3 impulse    = {};
};

struct RagdollComponent {
    Physics::RagdollID ragdollID {};
    AssetID            skeletonAsset {};

    RagdollState state     = RagdollState::Inactive;
    RagdollState prevState = RagdollState::Inactive;

    uint32_t jointOffset = 0;
    uint32_t jointCount  = 0;

    bool isAddedToPhysics = false;
};

};
} // namespace ZHLN
