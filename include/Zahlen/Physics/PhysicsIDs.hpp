// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Zahlen/Core/ResourceID.hpp>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <type_traits>

namespace ZHLN::Physics {

struct ShapeCache;
struct RagdollManager;

// Generational handle to a runtime triangle-mesh collision shape stored inside
// the physics ShapeCache (created via ISimulation::CreateTriangleMeshShape).
// Zero is the invalid sentinel; live handles carry a non-zero generation in
// the upper 32 bits and a slot index in the lower 32 bits.
struct CollisionShapeTag {
  private:
    friend struct ShapeCache;
    template <typename T>
    [[nodiscard]] static constexpr auto Raw(T id) noexcept -> uint64_t {
        return id._raw;
    }
};
using CollisionShapeID = ZHLN::ResourceID<CollisionShapeTag, 0>;

static_assert(sizeof(CollisionShapeID) == 8 && std::is_standard_layout_v<CollisionShapeID> &&
              std::is_trivially_copyable_v<CollisionShapeID>);

// Naming taxonomy for the four concepts that used to share the word "Handle":
//
//   1. inert numeric key         -> *ID   (BodyID, RagdollID)
//   2. non-owning domain facade  -> a noun (Simulation, GraphicsDevice)
//   3. scoped begin/end token    -> *Scope (FrameScope, SessionScope)
//   4. owning allocation         -> std::unique_ptr<T> / *Instance
//
// A physics slot is a key, not a body: it owns nothing and has no methods that
// act on the simulation. Hand it to the PhysicsContext/Simulation capability.
//
// Physics slots are not ECS entities. The 64-bit packing is shared with Jolt
// user data, but the distinct type prevents accidental cross-service use.
// Zero-initialized memory ({0, 0}, Pack() == 0) is the universal null sentinel;
// live body slots always have generation >= 1.
struct BodyID {
    uint32_t index      = 0;
    uint32_t generation = 0;

    [[nodiscard]] constexpr auto IsValid() const noexcept -> bool {
        return generation != 0;
    }
    [[nodiscard]] constexpr explicit operator bool() const noexcept {
        return IsValid();
    }
    [[nodiscard]] constexpr auto Pack() const noexcept -> uint64_t {
        return (static_cast<uint64_t>(generation) << 32) | index;
    }
    [[nodiscard]] static constexpr auto Unpack(uint64_t raw) noexcept -> BodyID {
        return {.index = static_cast<uint32_t>(raw), .generation = static_cast<uint32_t>(raw >> 32)};
    }
    constexpr auto operator<=>(const BodyID&) const noexcept = default;
};

// A ragdoll uses a separate generational pool from rigid bodies.
struct RagdollTag {
  private:
    friend struct RagdollManager;
    template <typename T>
    [[nodiscard]] static constexpr auto Raw(T id) noexcept -> uint64_t {
        return id._raw;
    }
};
using RagdollID = ZHLN::ResourceID<RagdollTag, 0>;

// Phantom role tags so TypedBodyID<Role> prevents accidentally passing a
// static body to AddImpulse or SetPose(KinematicBodyID, ...).
struct StaticBodyTag {};
struct KinematicBodyTag {};
struct DynamicBodyTag {};
struct CharacterBody;

// A body ID that remembers the role it was created as: handing a
// CharacterID where a DynamicBodyID belongs is a compile error. The
// implicit conversion back to BodyID keeps role-agnostic calls (queries,
// Destroy, raycasts) frictionless; the As* accessors narrow the other way at
// runtime.
template <typename Role>
struct TypedBodyID {
    uint32_t index      = 0;
    uint32_t generation = 0;

    [[nodiscard]] constexpr auto IsValid() const noexcept -> bool {
        return generation != 0;
    }
    [[nodiscard]] constexpr explicit operator bool() const noexcept {
        return IsValid();
    }
    [[nodiscard]] constexpr auto Pack() const noexcept -> uint64_t {
        return (static_cast<uint64_t>(generation) << 32) | index;
    }
    [[nodiscard]] static constexpr auto From(BodyID id) noexcept -> TypedBodyID {
        return {.index = id.index, .generation = id.generation};
    }
    constexpr operator BodyID() const noexcept {
        return {.index = index, .generation = generation};
    }
    constexpr auto operator<=>(const TypedBodyID&) const noexcept = default;
};

using StaticBodyID    = TypedBodyID<StaticBodyTag>;
using KinematicBodyID = TypedBodyID<KinematicBodyTag>;
using DynamicBodyID   = TypedBodyID<DynamicBodyTag>;
using CharacterID     = TypedBodyID<CharacterBody>;

// Constraints use their own generational pool, packed like BodyID.
// Zero-initialized memory ({0, 0}, Pack() == 0) is the universal null sentinel.
struct ConstraintID {
    uint32_t index      = 0;
    uint32_t generation = 0;

    [[nodiscard]] constexpr auto IsValid() const noexcept -> bool {
        return generation != 0;
    }
    [[nodiscard]] constexpr explicit operator bool() const noexcept {
        return IsValid();
    }
    [[nodiscard]] constexpr auto Pack() const noexcept -> uint64_t {
        return (static_cast<uint64_t>(generation) << 32) | index;
    }
    [[nodiscard]] static constexpr auto Unpack(uint64_t raw) noexcept -> ConstraintID {
        return {.index = static_cast<uint32_t>(raw), .generation = static_cast<uint32_t>(raw >> 32)};
    }
    constexpr auto operator<=>(const ConstraintID&) const noexcept = default;
};

// The constraint payload structs live in PhysicsValues.hpp; they are named
// here only as tags so the ID vocabulary stays one header below payloads.
struct FixedConstraint;
struct PointConstraint;
struct DistanceConstraint;
struct HingeConstraint;
struct SliderConstraint;
struct ConeConstraint;

// A constraint ID that remembers which constraint kind it creates: handing a
// HingeConstraintID to SetTargetPosition is a compile error, not a silent
// no-op. Implicitly converts to ConstraintID for slot storage.
template <typename Kind>
struct TypedConstraintID {
    uint32_t index      = 0;
    uint32_t generation = 0;

    [[nodiscard]] constexpr auto IsValid() const noexcept -> bool {
        return generation != 0;
    }
    [[nodiscard]] constexpr explicit operator bool() const noexcept {
        return IsValid();
    }
    [[nodiscard]] constexpr auto Pack() const noexcept -> uint64_t {
        return (static_cast<uint64_t>(generation) << 32) | index;
    }
    [[nodiscard]] static constexpr auto From(ConstraintID id) noexcept -> TypedConstraintID {
        return {.index = id.index, .generation = id.generation};
    }
    constexpr operator ConstraintID() const noexcept {
        return {.index = index, .generation = generation};
    }
    constexpr auto operator<=>(const TypedConstraintID&) const noexcept = default;
};

using FixedConstraintID    = TypedConstraintID<FixedConstraint>;
using PointConstraintID    = TypedConstraintID<PointConstraint>;
using DistanceConstraintID = TypedConstraintID<DistanceConstraint>;
using HingeConstraintID    = TypedConstraintID<HingeConstraint>;
using SliderConstraintID   = TypedConstraintID<SliderConstraint>;
using ConeConstraintID     = TypedConstraintID<ConeConstraint>;

static_assert(sizeof(BodyID) == 8 && std::is_standard_layout_v<BodyID> && std::is_trivially_copyable_v<BodyID>);
static_assert(sizeof(RagdollID) == 8 && std::is_standard_layout_v<RagdollID> && std::is_trivially_copyable_v<RagdollID>);
static_assert(sizeof(ConstraintID) == 8 && std::is_standard_layout_v<ConstraintID> && std::is_trivially_copyable_v<ConstraintID>);
static_assert(sizeof(TypedConstraintID<FixedConstraint>) == 8 && std::is_standard_layout_v<TypedConstraintID<FixedConstraint>> &&
              std::is_trivially_copyable_v<TypedConstraintID<FixedConstraint>>);
static_assert(sizeof(StaticBodyID) == 8 && std::is_standard_layout_v<StaticBodyID> &&
              std::is_trivially_copyable_v<StaticBodyID>);

} // namespace ZHLN::Physics

template <>
struct std::hash<ZHLN::Physics::BodyID> {
    [[nodiscard]] constexpr auto operator()(ZHLN::Physics::BodyID id) const noexcept -> std::size_t {
        return std::hash<uint64_t> {}(id.Pack());
    }
};

template <typename Role>
struct std::hash<ZHLN::Physics::TypedBodyID<Role>> {
    [[nodiscard]] constexpr auto operator()(ZHLN::Physics::TypedBodyID<Role> id) const noexcept -> std::size_t {
        return std::hash<uint64_t> {}(id.Pack());
    }
};

template <>
struct std::hash<ZHLN::Physics::ConstraintID> {
    [[nodiscard]] constexpr auto operator()(ZHLN::Physics::ConstraintID id) const noexcept -> std::size_t {
        return std::hash<uint64_t> {}(id.Pack());
    }
};

template <typename Kind>
struct std::hash<ZHLN::Physics::TypedConstraintID<Kind>> {
    [[nodiscard]] constexpr auto operator()(ZHLN::Physics::TypedConstraintID<Kind> id) const noexcept -> std::size_t {
        return std::hash<uint64_t> {}(id.Pack());
    }
};
