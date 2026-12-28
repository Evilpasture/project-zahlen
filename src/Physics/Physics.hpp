// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Zahlen/Math/Angles.hpp>
#include <Zahlen/Math/Camera.hpp>
#include <optional>
// clang-format off
#include <Jolt/Jolt.h>
#include <Jolt/Geometry/Plane.h>
#include <Jolt/Math/DVec3.h>
#include <Jolt/Math/Vec3.h>
#include <Jolt/Math/Vec4.h>
#include <Jolt/Math/Quat.h>
#include <Jolt/Physics/Body/BodyID.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Collision/Shape/Shape.h>
#include <Jolt/Physics/Ragdoll/Ragdoll.h>
#include <Zahlen/Config.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/Math/Vec4.hpp>
#include <Zahlen/Core/FunctionRef.hpp>
#include <Zahlen/Core/Optional.hpp>
#include <Zahlen/Physics/IDs.hpp>
#include <Zahlen/Physics/Values.hpp>
#include <Zahlen/Physics/Shapes.hpp>
#include <Zahlen/Render/Vertex.hpp>
// clang-format on

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <variant>
#include <vector>
#include <type_traits>

namespace ZHLN {

namespace Layers {
enum class ID : JPH::ObjectLayer { NON_MOVING = 0, MOVING = 1 };
}
namespace BroadPhaseLayers {
enum class ID : uint8_t { NON_MOVING = 0, MOVING = 1 };
}

namespace Physics {
struct World;
struct RawContactRecord;

struct RagdollPartParams {
    uint32_t       jointIndex;
    int            parentJointIndex = -1;
    JPH::ShapeRefC shape            = nullptr;
    float          mass             = 10.0f;

    ZHLN::DVec3 position {};
    JPH::Quat     rotation = JPH::Quat::sIdentity();

    ZHLN::FVec3 twistAxis {1.0f, 0.0f, 0.0f};
    ZHLN::FVec3 planeNormal {0.0f, 1.0f, 0.0f};

    float coneAngle = 0.0f;
    float twistMin  = -0.1f;
    float twistMax  = 0.1f;

    bool  enableMotors  = true;
    float maxMotorForce = 100.0f;
};

struct RagdollStepParams {
    RagdollID               handle {};
    uint32_t                jointCount         = 0;
    DVec3                   rootPosition       = {};
    FVec3                   initialVelocity    = {};
    std::span<const Mat4x4> kinematicPose      = {};
    bool                    activateIfInactive = false;
    bool                    removeFromPhysics  = false;
    bool                    driveMotors        = false;
    bool                    readPose           = false;
    bool                    forceDynamicBlend  = false;
};

struct RagdollStepResult {
    bool  activated     = false;
    bool  removed       = false;
    bool  hasPose       = false;
    DVec3 actualRootPos = {};
};

struct CullResult {
    Physics::BodyID* results;
    uint32_t      count;
};

static_assert(
    (std::is_standard_layout_v<RaycastResult> && std::is_trivially_copyable_v<RaycastResult>) &&
    (std::is_trivially_default_constructible_v<CullResult> && std::is_trivially_copyable_v<CullResult>)
);

// Runtime-held body shape for chain dispatch and prefab colliders. Not a
// wire type and never an argument to creation: a caller that only knows the
// shape at runtime holds one of these, then re-dispatches through the typed
// CreateBody<S> so each creation call still names its shape statically.
using ShapeVariant = std::variant<Box, Sphere, Capsule, Cylinder, Plane, TriangleMesh, CollisionShapeID, HeightField, Compound>;

using ConvexShapeVariant = std::variant<Box, Sphere, Capsule, Cylinder>;

// Runtime-held constraint parameters for the mailbox; creation goes through
// the typed CreateConstraint<C> template, never through this variant directly.
using ConstraintVariant =
    std::variant<FixedConstraint, PointConstraint, DistanceConstraint, HingeConstraint, SliderConstraint, ConeConstraint>;

// Resolved body-creation modifiers (a chain's SurfaceMaterial /
// PhysicsMaterialID / CollisionFilter / MovingBroadphase nodes, or defaults).
// Not a wire type: chain dispatchers fill one and hand it to CreateBody.
struct BodyModifiers {
    SurfaceMaterial   surface {};
    PhysicsMaterialID materialID         = PhysicsMaterialID::Default;
    CollisionFilter   filter {};
    bool              hasSurface         = false;
    bool              hasMaterialID      = false;
    bool              movingBroadphase   = false;
    bool              isSensor           = false;
    bool              detectStaticBodies = false;
};

auto CreateMeshShape(const VertexPosition* vertices, uint32_t vertexCount, const uint32_t* indices, uint32_t indexCount) -> JPH::ShapeRefC;
auto CreateHeightFieldShape(const float* heights, int sampleCount, float worldSize) -> JPH::ShapeRefC;
auto GetBodyID(const World& world, Physics::BodyID handle) -> JPH::BodyID;

} // namespace Physics

class PhysicsContext {
  public:
    PhysicsContext();
    ~PhysicsContext();

    PhysicsContext(const PhysicsContext&)                    = delete;
    auto operator=(const PhysicsContext&) -> PhysicsContext& = delete;

    PhysicsContext(const PhysicsConfig& cfg);

    void               Step(float deltaTime);
    [[nodiscard]] auto GetActiveBodyCount() const -> uint32_t;
    [[nodiscard]] auto GetMemoryUsage() const -> size_t;
    void TraceDiagnostics() const;

    struct Impl;
    [[nodiscard]] auto GetWorld() const -> const Physics::World&;

    void OptimizeBroadphase();

    // Level-unload seam: drop cached mesh flyweights; bodies and queued
    // commands keep their own shape references. Primitive cache is unchanged.
    void ClearMeshShapeCache() noexcept;

    // Bake an immutable triangle-mesh shape immediately without retaining CPU
    // vertex/index copies. Returns invalid CollisionShapeID{} on bad input.
    [[nodiscard]] auto CreateTriangleMeshShape(
        std::span<const FVec3> vertices, std::span<const uint32_t> indices
    ) noexcept -> Physics::CollisionShapeID;
    void               DestroyTriangleMeshShape(Physics::CollisionShapeID id) noexcept;
    [[nodiscard]] auto HasTriangleMeshShape(Physics::CollisionShapeID id) const noexcept -> bool;

    // --- Role-named body creation --------------------------------------------
    // Layer, activation and sleep policy are derived from the creation method
    // name so they cannot contradict the role at the call site. A FixedCompound
    // converts to a runtime Compound inside WithShapeVariant (its node array
    // lives in this frame); every other shape goes into the variant directly.
    template <Physics::StaticShape S, Physics::StaticBodyModifier... Mods>
        requires (!((std::same_as<Mods, Physics::SurfaceMaterial> || ...) &&
                    (std::same_as<Mods, Physics::PhysicsMaterialID> || ...)))
    [[nodiscard]] auto CreateStaticBody(const S& shape, const Physics::Pose& pose, const Mods&... mods) -> Physics::StaticBodyID {
        return WithShapeVariant(shape, [&](const Physics::ShapeVariant& variant) {
            return CreateStaticBodyImpl(variant, pose, ResolveModifiers(mods...));
        });
    }
    template <Physics::DynamicShape S, Physics::RigidBodyModifier... Mods>
        requires (!((std::same_as<Mods, Physics::SurfaceMaterial> || ...) &&
                    (std::same_as<Mods, Physics::PhysicsMaterialID> || ...)))
    [[nodiscard]] auto CreateKinematicBody(const S& shape, const Physics::Pose& pose, const Mods&... mods)
        -> Physics::KinematicBodyID {
        return WithShapeVariant(shape, [&](const Physics::ShapeVariant& variant) {
            return CreateKinematicBodyImpl(variant, pose, ResolveModifiers(mods...));
        });
    }
    template <Physics::DynamicShape S, Physics::RigidBodyModifier... Mods>
        requires (!((std::same_as<Mods, Physics::SurfaceMaterial> || ...) &&
                    (std::same_as<Mods, Physics::PhysicsMaterialID> || ...)))
    [[nodiscard]] auto CreateDynamicBody(const S& shape, const Physics::Pose& pose,
                                         const Physics::DynamicMotion& motion, const Mods&... mods)
        -> Physics::DynamicBodyID {
        return WithShapeVariant(shape, [&](const Physics::ShapeVariant& variant) {
            return CreateDynamicBodyImpl(variant, pose, motion, ResolveModifiers(mods...));
        });
    }
    template <Physics::CharacterShape S, Physics::CharacterModifier... Mods>
    [[nodiscard]] auto CreateCharacter(const S& shape, const Physics::CharacterBody& role, const Mods&... mods)
        -> Physics::CharacterID {
        return WithShapeVariant(shape, [&](const Physics::ShapeVariant& variant) {
            return CreateCharacterImpl(variant, role, ResolveModifiers(mods...));
        });
    }
    // Overloads for callers that already resolved modifiers (chain dispatchers).
    template <Physics::StaticShape S>
    [[nodiscard]] auto CreateStaticBody(const S& shape, const Physics::Pose& pose, const Physics::BodyModifiers& mods)
        -> Physics::StaticBodyID {
        return WithShapeVariant(shape, [&](const Physics::ShapeVariant& variant) {
            return CreateStaticBodyImpl(variant, pose, mods);
        });
    }
    template <Physics::DynamicShape S>
    [[nodiscard]] auto CreateKinematicBody(const S& shape, const Physics::Pose& pose, const Physics::BodyModifiers& mods)
        -> Physics::KinematicBodyID {
        return WithShapeVariant(shape, [&](const Physics::ShapeVariant& variant) {
            return CreateKinematicBodyImpl(variant, pose, mods);
        });
    }
    template <Physics::DynamicShape S>
    [[nodiscard]] auto CreateDynamicBody(const S& shape, const Physics::Pose& pose,
                                         const Physics::DynamicMotion& motion, const Physics::BodyModifiers& mods)
        -> Physics::DynamicBodyID {
        return WithShapeVariant(shape, [&](const Physics::ShapeVariant& variant) {
            return CreateDynamicBodyImpl(variant, pose, motion, mods);
        });
    }
    template <Physics::CharacterShape S>
    [[nodiscard]] auto CreateCharacter(const S& shape, const Physics::CharacterBody& role, const Physics::BodyModifiers& mods)
        -> Physics::CharacterID {
        return WithShapeVariant(shape, [&](const Physics::ShapeVariant& variant) {
            return CreateCharacterImpl(variant, role, mods);
        });
    }

    // --- Role narrowing (ISimulation tier) ------------------------------------
    // BodyID -> typed ID while the slot is alive with that role's motion type;
    // Invalid ID otherwise (wrong role, stale generation, wrong state).
    [[nodiscard]] auto AsDynamic(Physics::BodyID body) const noexcept -> Physics::DynamicBodyID;
    [[nodiscard]] auto AsKinematic(Physics::BodyID body) const noexcept -> Physics::KinematicBodyID;
    [[nodiscard]] auto AsCharacter(Physics::BodyID body) const noexcept -> Physics::CharacterID;

    [[nodiscard]] auto CharacterVelocity(Physics::CharacterID handle) const -> ZHLN::FVec3;

    // Physics owns the Jolt instance and per-ragdoll articulation state; ECS components borrow a generational handle.
    auto CreateSkeletalRagdoll(
        JPH::Ref<JPH::Skeleton> skeleton, std::span<const Physics::RagdollPartParams> parts,
        std::span<const Mat4x4> inverseBindMatrices = {}
    ) -> Physics::RagdollID;
    void               DestroyRagdoll(Physics::RagdollID handle) noexcept;
    void               DestroyRagdolls(std::span<const Physics::RagdollID> handles) noexcept;
    [[nodiscard]] auto RagdollJointCount(Physics::RagdollID handle) const noexcept -> std::optional<uint32_t>;
    auto               ApplyRagdollHitReaction(Physics::RagdollID handle, uint32_t jointIndex, float weight, float decayRate) noexcept -> bool;
    [[nodiscard]] auto DecayRagdollArticulation(Physics::RagdollID handle, float dt) noexcept -> std::optional<bool>;
    [[nodiscard]] auto StepRagdollArticulation(
        const Physics::RagdollStepParams& params, std::vector<Mat4x4>& outSkinningMatrices
    ) -> Physics::RagdollStepResult;
    void               AddRagdollImpulse(Physics::RagdollID handle, uint32_t jointIndex, ZHLN::FVec3 impulse) noexcept;
    // Generation-safe lookups: empty optional when the handle is stale or missing.
    [[nodiscard]] auto BodyPosition(Physics::BodyID handle) const noexcept -> std::optional<DVec3>;
    [[nodiscard]] auto BodyState(Physics::BodyID handle) const noexcept -> std::optional<Physics::BodyStateSnapshot>;
    [[nodiscard]] auto BodyLinearVelocity(Physics::BodyID handle) const noexcept -> std::optional<FVec3>;
    void ForEachBodyState(
        std::span<const Physics::BodyID>                                              handles,
        FunctionRef<void(size_t index, const Physics::BodyStateSnapshot& state) const> visit
    ) const noexcept;

    void               SetCollisionFilter(Physics::BodyID handle, Physics::CollisionFilter filter);
    [[nodiscard]] auto GetDebugDrawData(bool drawShapes = true, bool drawConstraints = true, bool wireframe = true) const -> Physics::DebugDrawData;
    // Fingerprinted: identical (friction, restitution) reuses one handle, so
    // body creation need not re-register. PhysicsMaterialID::Default (0) is
    // Jolt friction 0.2 / restitution 0.0.
    [[nodiscard]] auto RegisterMaterial(Physics::SurfaceMaterial material) -> Physics::PhysicsMaterialID;

    void DestroyBody(Physics::BodyID handle);
    // Queue an entire scene cleanup under one shadow lock. Stale, null and
    // duplicate handles are ignored using the same validation as DestroyBody.
    void DestroyBodies(std::span<const Physics::BodyID> handles);

    // Role-scoped mutations: the typed ID is the proof that the slot holds
    // that role, so a character velocity can never be written to a box.
    void SetVelocity(Physics::DynamicBodyID handle, ZHLN::FVec3 velocity);
    void SetVelocity(Physics::CharacterID handle, ZHLN::FVec3 velocity);
    void SetPose(Physics::CharacterID handle, ZHLN::DVec3 position);
    // Teleports a kinematic (scripted) rigid body. SetPose(CharacterID) only
    // works on CharacterVirtual bodies; rigid-body handles need this instead.
    // Static bodies cannot be moved in the broadphase and have no setter.
    void SetPose(Physics::KinematicBodyID handle, ZHLN::DVec3 position, ZHLN::Quat rotation = ZHLN::Quat::Identity());

    auto               GetCharacterVelocity(Physics::CharacterID handle) const -> JPH::Vec3;
    // Vertical half-extent of a character's collision shape, i.e. the distance
    // from the body origin (capsule centre) to the soles of its feet. Gameplay
    // needs this to place feet-referenced spawn points -- Source's
    // info_player_start and info_teleport_destination origins are at the floor.
    // Returns 0 for stale or non-character handles.
    [[nodiscard]] auto GetCharacterGroundOffset(Physics::CharacterID handle) const -> float;
    [[nodiscard]] auto IsCharacterOnGround(Physics::CharacterID handle) const -> bool;
    [[nodiscard]] auto IsBodyDynamic(Physics::BodyID handle) const -> bool;
    [[nodiscard]] auto IsSensor(Physics::BodyID handle) const noexcept -> bool;
    auto               GetRotation(JPH::BodyID bodyID) const -> JPH::Quat;
    void               AddImpulse(Physics::DynamicBodyID handle, ZHLN::FVec3 impulse);

    void AddRadialImpulse(ZHLN::DVec3 center, float radius, float maxImpulse);

    void               ClearContactEvents() noexcept;
    [[nodiscard]] auto GetContactEvents() const -> std::pair<const Physics::RawContactRecord*, size_t>;
    [[nodiscard]] auto CopyContactEvents(Physics::ContactEvent* outEvents, uint32_t capacity) const noexcept -> uint32_t;
    [[nodiscard]] auto CopySensorContactEvents(Physics::ContactEvent* outEvents, uint32_t capacity) const noexcept -> uint32_t;

    // Typed constraint creation: the parameter struct names the kind, so a
    // hinge's limits can never be fed to a slider. The mailbox re-dispatches
    // through ConstraintVariant; no runtime type enum crosses this API.
    template <Physics::Constraint C>
    [[nodiscard]] auto CreateConstraint(Physics::BodyID b1, Physics::BodyID b2, const C& params)
        -> Physics::TypedConstraintID<std::remove_cvref_t<C>> {
        return Physics::TypedConstraintID<std::remove_cvref_t<C>>::From(
            CreateConstraintVariant(b1, b2, Physics::ConstraintVariant {params}));
    }
    void SetTargetAngle(Physics::TypedConstraintID<Physics::HingeConstraint> handle, ZHLN::RadF angle);
    void SetTargetPosition(Physics::TypedConstraintID<Physics::SliderConstraint> handle, float position);

    [[nodiscard]] auto
        Raycast(ZHLN::DVec3 origin, ZHLN::FVec3 direction, float maxDistance = 1000.0f, Physics::BodyID ignore = {}) const
            -> std::optional<Physics::RaycastResult>;

    // Queries return their own result vector. No caller-owned container
    // reference crosses this boundary: JPH::Array is a vendor type, and an
    // out-param `Container<T>&` is the same mutable-ownership leak as a
    // container-returning getter.
    [[nodiscard]] auto RaycastAll(
        ZHLN::DVec3       origin,
        ZHLN::FVec3        direction,
        float               maxDistance,
        Physics::BodyID ignore = {}
    ) const -> std::vector<Physics::RaycastResult>;

    [[nodiscard]] auto RaycastPenetration(ZHLN::DVec3 origin, ZHLN::FVec3 direction, float maxDistance = 1000.0f, Physics::BodyID ignore = {}) const
        -> std::optional<Physics::RaycastPenetrationResult>;

    [[nodiscard]] auto RaycastAllPenetrations(
        ZHLN::DVec3       origin,
        ZHLN::FVec3        direction,
        float               maxDistance,
        Physics::BodyID ignore = {}
    ) const -> std::vector<Physics::RaycastPenetrationResult>;

    template <Physics::ConvexShape S>
    [[nodiscard]] auto Shapecast(
        const S&        shape,
        ZHLN::DVec3     pos,
        ZHLN::Quat      rot,
        ZHLN::FVec3     direction,
        float           maxDistance = 1000.0f,
        Physics::BodyID ignore      = {}
    ) const -> std::optional<Physics::ShapeCastResult> {
        return ShapecastVariant(Physics::ConvexShapeVariant {shape}, pos, rot, direction, maxDistance, ignore);
    }

    template <Physics::ConvexShape S>
    [[nodiscard]] auto Overlap(
        const S&    shape,
        ZHLN::DVec3 pos,
        ZHLN::Quat  rot = ZHLN::Quat::Identity()
    ) const -> std::vector<Physics::BodyID> {
        return OverlapVariant(Physics::ConvexShapeVariant {shape}, pos, rot);
    }

    [[nodiscard]] auto OverlapSphere(ZHLN::DVec3 center, float radius) const -> std::vector<Physics::BodyID>;
    [[nodiscard]] auto OverlapAABB(ZHLN::DVec3 minBox, ZHLN::DVec3 maxBox) const -> std::vector<Physics::BodyID>;
    [[nodiscard]] auto QueryAABB(ZHLN::DVec3 min, ZHLN::DVec3 max) const -> std::vector<Physics::BodyID>;
    [[nodiscard]] auto FrustumCull(const JPH::Mat44& viewProj, const Frustum& frustum) const -> std::vector<Physics::BodyID>;

    [[nodiscard]] auto GetBodyID(JPH::BodyID bodyID) const -> Physics::BodyID;

    [[nodiscard]] auto GetInternalSystem() noexcept -> JPH::PhysicsSystem&;
    [[nodiscard]] auto GetInternalSystem() const noexcept -> const JPH::PhysicsSystem&;
    [[nodiscard]] auto GetInternalWorld() noexcept -> Physics::World&;
    [[nodiscard]] auto GetInternalWorld() const noexcept -> const Physics::World&;

    // Overloads for chain dispatchers that already parsed variants.
    [[nodiscard]] auto CreateConstraintVariant(Physics::BodyID b1, Physics::BodyID b2, const Physics::ConstraintVariant& params)
        -> Physics::ConstraintID;
    [[nodiscard]] auto ShapecastVariant(
        const Physics::ConvexShapeVariant& shape,
        ZHLN::DVec3                        pos,
        ZHLN::Quat                         rot,
        ZHLN::FVec3                        direction,
        float                              maxDistance,
        Physics::BodyID                    ignore
    ) const -> std::optional<Physics::ShapeCastResult>;
    [[nodiscard]] auto OverlapVariant(
        const Physics::ConvexShapeVariant& shape,
        ZHLN::DVec3                        pos,
        ZHLN::Quat                         rot
    ) const -> std::vector<Physics::BodyID>;

  private:
    [[nodiscard]] auto ResolveConvexShape(const Physics::ConvexShapeVariant& shape) const -> JPH::ShapeRefC;

    [[nodiscard]] static auto ResolveModifiers() noexcept -> Physics::BodyModifiers { return {}; }
    [[nodiscard]] static auto ResolveModifiers(const Physics::SurfaceMaterial& m) noexcept -> Physics::BodyModifiers {
        return Physics::BodyModifiers {.surface = m, .hasSurface = true};
    }
    [[nodiscard]] static auto ResolveModifiers(Physics::PhysicsMaterialID id) noexcept -> Physics::BodyModifiers {
        return Physics::BodyModifiers {.materialID = id, .hasMaterialID = true};
    }
    [[nodiscard]] static auto ResolveModifiers(const Physics::CollisionFilter& f) noexcept -> Physics::BodyModifiers {
        return Physics::BodyModifiers {.filter = f};
    }
    [[nodiscard]] static auto ResolveModifiers(const Physics::MovingBroadphase&) noexcept -> Physics::BodyModifiers {
        return Physics::BodyModifiers {.movingBroadphase = true};
    }
    [[nodiscard]] static auto ResolveModifiers(const Physics::Sensor& s) noexcept -> Physics::BodyModifiers {
        return Physics::BodyModifiers {.isSensor = true, .detectStaticBodies = s.detectStaticBodies};
    }
    template <Physics::StaticBodyModifier First, Physics::StaticBodyModifier... Rest>
    [[nodiscard]] static auto ResolveModifiers(const First& first, const Rest&... rest) noexcept -> Physics::BodyModifiers {
        Physics::BodyModifiers out = ResolveModifiers(first);
        const auto    merge = [&out](const auto& mod) {
            using Mod = std::remove_cvref_t<decltype(mod)>;
            if constexpr (std::is_same_v<Mod, Physics::SurfaceMaterial>) {
                out.surface    = mod;
                out.hasSurface = true;
            } else if constexpr (std::is_same_v<Mod, Physics::PhysicsMaterialID>) {
                out.materialID    = mod;
                out.hasMaterialID = true;
            } else if constexpr (std::is_same_v<Mod, Physics::CollisionFilter>) {
                out.filter = mod;
            } else if constexpr (std::is_same_v<Mod, Physics::MovingBroadphase>) {
                out.movingBroadphase = true;
            } else if constexpr (std::is_same_v<Mod, Physics::Sensor>) {
                out.isSensor           = true;
                out.detectStaticBodies = mod.detectStaticBodies;
            }
        };
        (merge(rest), ...);
        return out;
    }

    // Jolt-facing plumbing behind the public Create*Body overloads.
    // A FixedCompound stamps its node array here (in the Create*Body frame,
    // which outlives the variant handed to Create*BodyImpl); everything else
    // converts directly.
    template <typename S>
    [[nodiscard]] static auto WithShapeVariant(const S& shape, auto&& fn) {
        if constexpr (Physics::kIsFixedCompound<S>) {
            const auto nodes = shape.MakeNodes();
            return fn(Physics::ShapeVariant {Physics::Compound {.children = nodes}});
        } else {
            return fn(Physics::ShapeVariant {shape});
        }
    }
    [[nodiscard]] auto ResolveShape(const Physics::ShapeVariant& shape, ZHLN::FVec3 scale) -> JPH::ShapeRefC;
    [[nodiscard]] auto CreateRigidBodyCore(const JPH::ShapeRefC& pinnedShape, ZHLN::DVec3 position, ZHLN::FVec4 rotation,
                                           JPH::EMotionType motionType, Layers::ID layer, JPH::EActivation activation,
                                           ZHLN::FVec3 velocity, uint32_t materialID, uint32_t category, uint32_t mask,
                                           bool isSensor = false, bool collideKinematicVsNonDynamic = false)
        -> Physics::BodyID;
    [[nodiscard]] auto CreateStaticBodyImpl(const Physics::ShapeVariant& shape, const Physics::Pose& pose,
                                            const Physics::BodyModifiers& mods) -> Physics::StaticBodyID;
    [[nodiscard]] auto CreateKinematicBodyImpl(const Physics::ShapeVariant& shape, const Physics::Pose& pose,
                                               const Physics::BodyModifiers& mods) -> Physics::KinematicBodyID;
    [[nodiscard]] auto CreateDynamicBodyImpl(const Physics::ShapeVariant& shape, const Physics::Pose& pose,
                                             const Physics::DynamicMotion& motion, const Physics::BodyModifiers& mods)
        -> Physics::DynamicBodyID;
    [[nodiscard]] auto CreateCharacterImpl(const Physics::ShapeVariant& shape, const Physics::CharacterBody& role,
                                           const Physics::BodyModifiers& mods) -> Physics::CharacterID;
    [[nodiscard]] auto CreateCharacterBody(const JPH::ShapeRefC& pinnedShape, const Physics::Plane& supportingVolume,
                                           const Physics::CharacterBody& role,
                                           const Physics::BodyModifiers& mods) -> Physics::BodyID;
    auto RegisterRagdoll(JPH::Ref<JPH::Ragdoll> ragdoll) -> Physics::RagdollID;
    std::unique_ptr<Impl> _impl;
};

}
