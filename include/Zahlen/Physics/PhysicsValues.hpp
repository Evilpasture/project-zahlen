// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Query results and creation descriptors that cross the engine's public
// boundary. Every field is spelled in ZHLN value types, so this header names no
// JPH type, no STL container and adds no Jolt include. PhysicsIDs.hpp is header
// only. Physics.hpp includes this header, so existing code sees the same types
// in the same namespace.

#include <Zahlen/Asset/AssetID.hpp>
// COM::Option is the boundary spelling of an optional field (constraint
// pivots, motor targets); sanctioned in configure/check_com_boundary.py.
#include <Zahlen/Core/COM/Types.hpp>
#include <Zahlen/Math/Angles.hpp>
#include <Zahlen/Math/Quat.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/Math/Vec4.hpp>
#include <Zahlen/Physics/PhysicsIDs.hpp>
#include <Zahlen/Physics/PhysicsShapes.hpp>
#include <cstddef>
#include <cmath>
#include <concepts>
#include <cstdint>
#include <type_traits>

namespace ZHLN::Physics {

struct DebugVertex {
    float    x, y, z;
    uint32_t color;
};

struct DebugDrawData {
    const DebugVertex* lines         = nullptr;
    size_t             lineCount     = 0;
    const DebugVertex* triangles     = nullptr;
    size_t             triangleCount = 0;
};

struct BodyStateSnapshot {
    ZHLN::FVec3 previousPosition {0.0f, 0.0f, 0.0f};
    ZHLN::FVec3 currentPosition {0.0f, 0.0f, 0.0f};
    ZHLN::FVec4 previousRotation {0.0f, 0.0f, 0.0f, 1.0f};
    ZHLN::FVec4 currentRotation {0.0f, 0.0f, 0.0f, 1.0f};
    bool        isCharacter = false;
    bool        valid       = false;
};

struct RaycastResult {
    BodyID      bodyID {};
    ZHLN::FVec3 normal {};
    ZHLN::DVec3 position {};
    float       fraction = 0.0f;
    bool        hasHit   = false;
};

// --- Spatial pose & motion slices ---------------------------------------------
// The role of a body is encoded directly in the creation method name
// (CreateStaticBody, CreateKinematicBody, CreateDynamicBody, CreateCharacter;
// SpawnStatic, SpawnKinematic, SpawnDynamic; InstantiateStatic, ...), so chain
// slices carry only orthogonal pose, motion, and modifier data.

struct Pose {
    ZHLN::DVec3 position {};
    ZHLN::Quat  rotation = ZHLN::Quat::Identity();
    ZHLN::FVec3 scale {1.0f, 1.0f, 1.0f};
};

struct DynamicMotion {
    ZHLN::FVec3 velocity {};
    // Spawn asleep (Jolt DontActivate); an active body or an impulse/velocity
    // change wakes it.
    bool startAsleep = false;
};

struct CharacterBody {
    ZHLN::DVec3 position {};
    // 45 degrees.
    RadF  maxSlopeAngle {0.785398163f};
    float maxStrength              = 100.0f;
    float padding                  = 0.02f;
    float penetrationRecoverySpeed = 1.0f;
    // Local-space half-space (n.Dot(p) + c <= 0) whose contacts count as
    // floor support. Absent = lower half of the resolved shape's bounds.
    COM::Option<Plane> supportingVolume {};
};

// --- Body creation modifiers ---------------------------------------------------
// Any subset may travel a creation chain alongside optional Pose /
// DynamicMotion / CharacterBody slices.

struct SurfaceMaterial {
    float friction    = 0.2f;
    float restitution = 0.0f;
};

struct CollisionFilter {
    uint32_t category = 0xFFFFFFFF;
    uint32_t mask     = 0xFFFFFFFF;
};

// Marker: park this static body in Jolt's MOVING broadphase (scripted statics
// that must be found by moving-layer queries). Kinematic and dynamic bodies
// are already there, so the marker changes nothing for them.
struct MovingBroadphase {};

// Presence in a creation chain marks a static, kinematic, or dynamic rigid body
// as a non-solid trigger volume: contacts are recorded without collision
// impulses, and raycasts/shape casts skip the slot while overlap queries still
// include it. Set detectStaticBodies on an active kinematic/dynamic sensor to
// report overlaps against static geometry as well.
struct Sensor {
    bool detectStaticBodies = false;
};

// Registered materials are identified by a wire-safe handle; Default (0) is
// Jolt friction 0.2 / restitution 0.0.
enum class PhysicsMaterialID : uint32_t { Default = 0 };

// Role-specific modifier policies: characters carry no Jolt rigid-body surface
// material, and moving bodies already sit in the MOVING broadphase so
// MovingBroadphase is only meaningful on statics.
template <typename T>
concept CharacterModifier = std::same_as<std::remove_cvref_t<T>, CollisionFilter>;

template <typename T>
concept RigidBodyModifier =
    std::same_as<std::remove_cvref_t<T>, SurfaceMaterial> ||
    std::same_as<std::remove_cvref_t<T>, PhysicsMaterialID> ||
    std::same_as<std::remove_cvref_t<T>, CollisionFilter> ||
    std::same_as<std::remove_cvref_t<T>, Sensor>;

template <typename T>
concept StaticBodyModifier =
    RigidBodyModifier<T> || std::same_as<std::remove_cvref_t<T>, MovingBroadphase>;

template <typename T>
concept StaticBodySlice =
    std::same_as<std::remove_cvref_t<T>, Pose> || StaticBodyModifier<T>;

template <typename T>
concept KinematicBodySlice =
    std::same_as<std::remove_cvref_t<T>, Pose> || RigidBodyModifier<T>;

template <typename T>
concept DynamicBodySlice =
    std::same_as<std::remove_cvref_t<T>, Pose> ||
    std::same_as<std::remove_cvref_t<T>, DynamicMotion> ||
    RigidBodyModifier<T>;

template <typename T>
concept CharacterSlice =
    std::same_as<std::remove_cvref_t<T>, Pose> ||
    std::same_as<std::remove_cvref_t<T>, CharacterBody> ||
    CharacterModifier<T>;

// --- Jolt-free query results ----------------------------------------------------
// ZHLN value types only: ISimulation can return these across the boundary.

enum class ContactType : uint8_t { Added = 0, Persisted = 1, Removed = 2 };

struct ContactEvent {
    BodyID      body1 {};
    BodyID      body2 {};
    ZHLN::DVec3 contactPoint  {};
    ZHLN::FVec3 contactNormal {};
    float       impulse       = 0.0f;
    ContactType type          = ContactType::Added;
    bool        isSensor      = false;
};

struct RaycastPenetrationResult {
    BodyID            bodyID {};
    ZHLN::DVec3       entryPosition {};
    ZHLN::DVec3       exitPosition {};
    ZHLN::FVec3       entryNormal {};
    ZHLN::FVec3       exitNormal {};
    float             entryFraction = 0.0f;
    float             exitFraction  = 0.0f;
    float             thickness     = 0.0f;
    PhysicsMaterialID materialID    = PhysicsMaterialID::Default;
    bool              hasHit        = false;
};

struct ShapeCastResult {
    BodyID      bodyID {};
    ZHLN::DVec3 contactPoint {};
    ZHLN::FVec3 contactNormal {};
    float       fraction = 0.0f;
    bool        hasHit   = false;
};

// --- Constraint wire structs ---------------------------------------------------
// One struct per constraint kind: the call carries the struct itself, never a
// runtime type tag plus a shared parameter bag, so a hinge's limits and a
// slider's travel cannot be mixed up at the call site.

struct MotorSettings {
    float maxImpulse = 0.0f;
};

// How a constraint's `pivot` is interpreted. Auto derives the anchor from the
// bodies' current relative pose; WorldSpace reads `pivot` as a world-space
// point; LocalSpace reads `pivot` as the matching offset from each body's own
// origin.
enum class ConstraintSpace : uint8_t { Auto, WorldSpace, LocalSpace };

struct FixedConstraint {
    ConstraintSpace space = ConstraintSpace::Auto;
    ZHLN::FVec3     pivot {};
};

struct PointConstraint {
    ConstraintSpace space = ConstraintSpace::Auto;
    ZHLN::FVec3     pivot {};
};

struct DistanceConstraint {
    float minDistance = 0.0f;
    float maxDistance = 0.0f;
};

struct HingeConstraint {
    // World-space hinge anchor and rotation axis.
    ZHLN::FVec3        pivot {};
    ZHLN::FVec3        axis {0.0f, 1.0f, 0.0f};
    RadF               minAngle {0.0f};
    RadF               maxAngle {0.0f};
    bool               limitEnabled      = false;
    COM::Option<RadF>  targetAngle {};
    float              maxFrictionTorque = 0.0f;
    MotorSettings      motor {};
};

struct SliderConstraint {
    ConstraintSpace space = ConstraintSpace::Auto;
    ZHLN::FVec3     pivot {};
    ZHLN::FVec3     axis {1.0f, 0.0f, 0.0f};
    float                    minPosition      = 0.0f;
    float                    maxPosition      = 0.0f;
    bool                     limitEnabled     = false;
    COM::Option<float>       targetPosition {};
    float                    maxFrictionForce = 0.0f;
    MotorSettings            motor {};
};

struct ConeConstraint {
    // World-space cone apex, twist axis and half-cone angle in radians.
    ZHLN::FVec3 pivot {};
    ZHLN::FVec3 axis {0.0f, 1.0f, 0.0f};
    RadF        halfAngle {0.0f};
};

template <typename C>
concept ConstraintDesc =
    std::same_as<std::remove_cvref_t<C>, FixedConstraint> ||
    std::same_as<std::remove_cvref_t<C>, PointConstraint> ||
    std::same_as<std::remove_cvref_t<C>, DistanceConstraint> ||
    std::same_as<std::remove_cvref_t<C>, HingeConstraint> ||
    std::same_as<std::remove_cvref_t<C>, SliderConstraint> ||
    std::same_as<std::remove_cvref_t<C>, ConeConstraint>;

static_assert(std::is_standard_layout_v<Pose> && std::is_trivially_copyable_v<Pose>);
static_assert(std::is_standard_layout_v<DynamicMotion> && std::is_trivially_copyable_v<DynamicMotion>);
static_assert(std::is_standard_layout_v<CharacterBody> && std::is_trivially_copyable_v<CharacterBody>);
static_assert(std::is_standard_layout_v<SurfaceMaterial> && std::is_trivially_copyable_v<SurfaceMaterial>);
static_assert(std::is_standard_layout_v<CollisionFilter> && std::is_trivially_copyable_v<CollisionFilter>);
static_assert(std::is_standard_layout_v<MovingBroadphase> && std::is_trivially_copyable_v<MovingBroadphase>);
static_assert(std::is_standard_layout_v<Sensor> && std::is_trivially_copyable_v<Sensor>);
static_assert(std::is_standard_layout_v<ContactEvent> && std::is_trivially_copyable_v<ContactEvent>);
static_assert(std::is_standard_layout_v<RaycastPenetrationResult> && std::is_trivially_copyable_v<RaycastPenetrationResult>);
static_assert(std::is_standard_layout_v<ShapeCastResult> && std::is_trivially_copyable_v<ShapeCastResult>);
static_assert(std::is_standard_layout_v<MotorSettings> && std::is_trivially_copyable_v<MotorSettings>);
static_assert(std::is_standard_layout_v<FixedConstraint> && std::is_trivially_copyable_v<FixedConstraint>);
static_assert(std::is_standard_layout_v<PointConstraint> && std::is_trivially_copyable_v<PointConstraint>);
static_assert(std::is_standard_layout_v<DistanceConstraint> && std::is_trivially_copyable_v<DistanceConstraint>);
static_assert(std::is_standard_layout_v<HingeConstraint> && std::is_trivially_copyable_v<HingeConstraint>);
static_assert(std::is_standard_layout_v<SliderConstraint> && std::is_trivially_copyable_v<SliderConstraint>);
static_assert(std::is_standard_layout_v<ConeConstraint> && std::is_trivially_copyable_v<ConeConstraint>);


} // namespace ZHLN::Physics
