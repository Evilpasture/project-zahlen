// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/COM/ISimulation.hpp
//
// Physics as the public API sees it. Creation descriptors travel via reflected
// ChainInNode lists (exactly one Physics shape node + at most one role node
// (StaticBody, KinematicBody, DynamicBody or CharacterBody) + role-legal
// modifiers from SurfaceMaterial, PhysicsMaterialID, CollisionFilter and
// MovingBroadphase) so new body properties or shape families never shift the
// vtable or read past caller-owned structs. The four *Raw creation methods are
// the tier below ergonomics; ECS components carry role-typed IDs directly, and
// role-agnostic queries narrow through AsDynamic / AsKinematic / AsCharacter.

#include <Zahlen/COM/Types.hpp>
#include <Zahlen/Core/COM/ArrayView.hpp>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Core/COM/Contract.hpp>
#include <Zahlen/Core/COM/IObject.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <Zahlen/ECS/Entity.hpp>
#include <Zahlen/Math/Quat.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/Physics/PhysicsShapes.hpp>
#include <Zahlen/Physics/PhysicsValues.hpp>

#include <cstdint>
#include <expected>
#include <type_traits>
#include <vector>

namespace ZHLN {

// Normalized sensor/trigger overlap event resolved to ECS entity handles when
// owned by components. Either entity is default-invalid when the corresponding
// body was created directly through ISimulation without an entity owner.
struct TriggerEvent {
    Entity               sensorEntity {};
    Entity               otherEntity {};
    Physics::BodyID      sensorBody {};
    Physics::BodyID      otherBody {};
    ZHLN::DVec3          contactPoint  {};
    ZHLN::FVec3          contactNormal {};
    Physics::ContactType type          = Physics::ContactType::Added;
};

// The physics vocabulary, checked rather than assumed.
static_assert(std::is_standard_layout_v<Physics::BodyID> && std::is_trivially_copyable_v<Physics::BodyID>);
static_assert(std::is_standard_layout_v<Physics::CollisionShapeID> && std::is_trivially_copyable_v<Physics::CollisionShapeID>);
static_assert(std::is_standard_layout_v<Physics::RaycastResult> && std::is_trivially_copyable_v<Physics::RaycastResult>);
static_assert(std::is_standard_layout_v<Physics::BodyStateSnapshot> && std::is_trivially_copyable_v<Physics::BodyStateSnapshot>);
static_assert(std::is_standard_layout_v<Physics::ContactEvent> && std::is_trivially_copyable_v<Physics::ContactEvent>);
static_assert(std::is_standard_layout_v<TriggerEvent> && std::is_trivially_copyable_v<TriggerEvent>);
static_assert(std::is_standard_layout_v<Physics::DebugDrawData> && std::is_trivially_copyable_v<Physics::DebugDrawData>);
static_assert(std::is_standard_layout_v<FVec3> && std::is_trivially_copyable_v<FVec3>);
static_assert(std::is_standard_layout_v<DVec3> && std::is_trivially_copyable_v<DVec3>);
static_assert(std::is_standard_layout_v<Quat> && std::is_trivially_copyable_v<Quat>);

struct ISimulation : COM::IObject {
    // Creates an immutable triangle-mesh collision shape inside the physics engine
    // without retaining CPU vertex/index copies. Destroying the ID drops the
    // cached slot; live rigid bodies retain their own internal shape reference.
    [[nodiscard]] virtual COM::Result<Physics::CollisionShapeID> CreateTriangleMeshShape(
        COM::Span<const FVec3> vertices, COM::Span<const uint32_t> indices
    ) noexcept = 0;
    [[nodiscard]] virtual bool HasTriangleMeshShape(Physics::CollisionShapeID id) const noexcept = 0;
    virtual void               DestroyTriangleMeshShape(Physics::CollisionShapeID id) noexcept = 0;

    [[nodiscard]] virtual Physics::RaycastResult Raycast(DVec3 origin, FVec3 direction, float maxDistance,
                                                         Physics::BodyID ignore) const noexcept = 0;

    [[nodiscard]] virtual COM::Result<Physics::ShapeCastResult> Shapecast(
        const COM::ChainInNode* shapeChain, DVec3 position, Quat rotation, FVec3 direction, float maxDistance,
        Physics::BodyID ignore) const noexcept = 0;

    [[nodiscard]] virtual COM::IArrayView<Physics::BodyID>* QueryBodiesInSphere(DVec3 center, float radius) const noexcept = 0;

    [[nodiscard]] virtual COM::Result<COM::IArrayView<Physics::BodyID>*> Overlap(const COM::ChainInNode* shapeChain, DVec3 position,
                                                                          Quat rotation) const noexcept = 0;

    // COM::Option is the boundary's spelling of the facade's std::optional:
    // a fixed layout of the value plus a flag, returned by value, with an
    // implicit conversion to std::optional in the caller's own TU.
    [[nodiscard]] virtual COM::Option<DVec3>                      BodyPosition(Physics::BodyID body) const noexcept = 0;
    // BodyStateSnapshot carries its own `valid` flag, so no Option wrapper.
    [[nodiscard]] virtual Physics::BodyStateSnapshot BodyState(Physics::BodyID body) const noexcept = 0;
    [[nodiscard]] virtual COM::Option<FVec3>                      BodyLinearVelocity(Physics::BodyID body) const noexcept = 0;

    [[nodiscard]] virtual FVec3 CharacterVelocity(Physics::CharacterID body) const noexcept = 0;
    [[nodiscard]] virtual float CharacterGroundOffset(Physics::CharacterID body) const noexcept = 0;
    [[nodiscard]] virtual bool  IsCharacterOnGround(Physics::CharacterID body) const noexcept = 0;
    [[nodiscard]] virtual bool  IsBodyDynamic(Physics::BodyID body) const noexcept = 0;

    // Role narrowing: BodyID -> typed ID while the slot is alive with that
    // role's motion type. Query hits (Raycast / Overlap / BodiesInSphere) hand
    // back role-agnostic BodyIDs and narrow here before mutating.
    // TypedBodyID already carries the {UINT32_MAX, UINT32_MAX} invalid
    // sentinel (IsValid()/operator bool), so no Option wrapper: an invalid
    // ID means wrong role, stale generation, or wrong state.
    [[nodiscard]] virtual Physics::DynamicBodyID   AsDynamic(Physics::BodyID body) const noexcept = 0;
    [[nodiscard]] virtual Physics::KinematicBodyID AsKinematic(Physics::BodyID body) const noexcept = 0;
    [[nodiscard]] virtual Physics::CharacterID     AsCharacter(Physics::BodyID body) const noexcept = 0;

    // Role-scoped mutations: the typed ID is the proof of role, so a
    // character velocity can never be written to a box.
    virtual void AddImpulse(Physics::DynamicBodyID body, FVec3 impulse) noexcept = 0;
    virtual void SetVelocity(Physics::DynamicBodyID body, FVec3 velocity) noexcept = 0;
    virtual void SetVelocity(Physics::CharacterID body, FVec3 velocity) noexcept = 0;
    virtual void SetPose(Physics::KinematicBodyID body, DVec3 position, Quat rotation) noexcept = 0;
    virtual void SetPose(Physics::CharacterID body, DVec3 position) noexcept = 0;

    // Constraints: creation takes a single-node ChainInNode carrying one
    // Constraint struct; motor target setters require the role-typed ID.
    [[nodiscard]] virtual COM::Result<Physics::ConstraintID> CreateConstraint(
        Physics::BodyID body1, Physics::BodyID body2, const COM::ChainInNode* constraintChain) noexcept = 0;
    virtual void SetTargetAngle(Physics::HingeConstraintID constraint, RadF angle) noexcept = 0;
    virtual void SetTargetPosition(Physics::SliderConstraintID constraint, float position) noexcept = 0;

    // Role-agnostic: any live rigid slot.
    virtual void SetCollisionFilter(Physics::BodyID body, Physics::CollisionFilter filter) noexcept = 0;
    // Fingerprinted material registration; identical (friction, restitution)
    // reuses one PhysicsMaterialID (Default = 0 is Jolt 0.2/0.0).
    virtual Physics::PhysicsMaterialID RegisterMaterial(Physics::SurfaceMaterial material) noexcept = 0;
    virtual void DestroyBody(Physics::BodyID body) noexcept = 0;
    virtual void DestroyBodies(COM::Span<const Physics::BodyID> bodies) noexcept = 0;
    virtual void DestroyRagdolls(COM::Span<const Physics::RagdollID> ragdolls) noexcept = 0;
    // Publishes model-space joint matrices for blended/kinematic ragdoll drive.
    virtual void QueueKinematicPose(uint32_t jointOffset, COM::Span<const Mat4x4> modelJoints) noexcept = 0;
    virtual void ClearMeshShapeCache() noexcept = 0;

    // Advances physics by one step. Note that IEngine::Tick already steps the
    // simulation on its fixed-timestep schedule; call this only when driving
    // physics yourself.
    virtual void Step(float deltaTime) noexcept = 0;

    // Creation tier: the chain must carry exactly one shape node (the shapes
    // the role accepts), optional Pose / DynamicMotion / CharacterBody slices,
    // and any role-legal modifiers (SurfaceMaterial or PhysicsMaterialID,
    // CollisionFilter, Sensor, and MovingBroadphase on statics only).
    [[nodiscard]] virtual COM::Result<Physics::StaticBodyID> CreateStaticBody(const COM::ChainInNode* shapeChain) noexcept = 0;
    [[nodiscard]] virtual COM::Result<Physics::KinematicBodyID> CreateKinematicBody(const COM::ChainInNode* shapeChain) noexcept = 0;
    [[nodiscard]] virtual COM::Result<Physics::DynamicBodyID> CreateDynamicBody(const COM::ChainInNode* shapeChain) noexcept = 0;
    [[nodiscard]] virtual COM::Result<Physics::CharacterID> CreateCharacter(const COM::ChainInNode* shapeChain) noexcept = 0;

    // Borrowed vertex spans owned by the engine's debug buffers. They stay
    // valid until the next call or the next step, and are never freed by the
    // caller -- the memory belongs to the library that allocated it.
    [[nodiscard]] virtual Physics::DebugDrawData DebugGeometry(bool shapes, bool constraints, bool wireframe) noexcept = 0;

    // Sensor queries and per-frame/per-step contact and trigger event views.
    [[nodiscard]] virtual bool                          IsSensor(Physics::BodyID body) const noexcept = 0;
    [[nodiscard]] virtual Entity                        EntityForBody(Physics::BodyID body) const noexcept = 0;
    [[nodiscard]] virtual COM::IArrayView<Physics::ContactEvent>* ReadContactEvents() const noexcept = 0;
    [[nodiscard]] virtual COM::IArrayView<TriggerEvent>*          ReadTriggerEvents() const noexcept = 0;

    // --- Inline bridge: compiled in the consumer's TU, never on the wire -----

    // Role-named creation without a hand-built chain: the shape and optional
    // Pose / DynamicMotion / CharacterBody + modifier slices travel as values
    // and the chain is assembled here. FixedCompound stamps its node array into
    // this frame and goes through the same chain virtual as any other compound
    // -- the requires-clause enforces the role's child policy, so a
    // FixedCompound<Placed<Plane>> into a dynamic body fails at compile time.
    template <Physics::StaticShape S, Physics::StaticBodySlice... Slices>
        requires (!Physics::kIsFixedCompound<S> &&
                  !((std::same_as<std::remove_cvref_t<Slices>, Physics::SurfaceMaterial> || ...) &&
                    (std::same_as<std::remove_cvref_t<Slices>, Physics::PhysicsMaterialID> || ...)))
    [[nodiscard]] auto CreateStaticBody(const S& shape, const Slices&... slices) noexcept
        -> COM::Result<Physics::StaticBodyID> {
        return CreateStaticBody(COM::InChain(shape, slices...));
    }
    template <typename... Children, Physics::StaticBodySlice... Slices>
        requires ((Physics::StaticCompoundChild<Children> && ...) &&
                  !((std::same_as<std::remove_cvref_t<Slices>, Physics::SurfaceMaterial> || ...) &&
                    (std::same_as<std::remove_cvref_t<Slices>, Physics::PhysicsMaterialID> || ...)))
    [[nodiscard]] auto CreateStaticBody(const Physics::FixedCompound<Children...>& shape,
                                        const Slices&...                           slices) noexcept
        -> COM::Result<Physics::StaticBodyID> {
        const auto nodes = shape.MakeNodes();
        return CreateStaticBody(COM::InChain(Physics::Compound {.children = nodes}, slices...));
    }

    template <Physics::DynamicShape S, Physics::KinematicBodySlice... Slices>
        requires (!Physics::kIsFixedCompound<S> &&
                  !((std::same_as<std::remove_cvref_t<Slices>, Physics::SurfaceMaterial> || ...) &&
                    (std::same_as<std::remove_cvref_t<Slices>, Physics::PhysicsMaterialID> || ...)))
    [[nodiscard]] auto CreateKinematicBody(const S& shape, const Slices&... slices) noexcept
        -> COM::Result<Physics::KinematicBodyID> {
        return CreateKinematicBody(COM::InChain(shape, slices...));
    }
    template <typename... Children, Physics::KinematicBodySlice... Slices>
        requires ((Physics::DynamicCompoundChild<Children> && ...) &&
                  !((std::same_as<std::remove_cvref_t<Slices>, Physics::SurfaceMaterial> || ...) &&
                    (std::same_as<std::remove_cvref_t<Slices>, Physics::PhysicsMaterialID> || ...)))
    [[nodiscard]] auto CreateKinematicBody(const Physics::FixedCompound<Children...>& shape,
                                           const Slices&...                           slices) noexcept
        -> COM::Result<Physics::KinematicBodyID> {
        const auto nodes = shape.MakeNodes();
        return CreateKinematicBody(COM::InChain(Physics::Compound {.children = nodes}, slices...));
    }

    template <Physics::DynamicShape S, Physics::DynamicBodySlice... Slices>
        requires (!Physics::kIsFixedCompound<S> &&
                  !((std::same_as<std::remove_cvref_t<Slices>, Physics::SurfaceMaterial> || ...) &&
                    (std::same_as<std::remove_cvref_t<Slices>, Physics::PhysicsMaterialID> || ...)))
    [[nodiscard]] auto CreateDynamicBody(const S& shape, const Slices&... slices) noexcept
        -> COM::Result<Physics::DynamicBodyID> {
        return CreateDynamicBody(COM::InChain(shape, slices...));
    }
    template <typename... Children, Physics::DynamicBodySlice... Slices>
        requires ((Physics::DynamicCompoundChild<Children> && ...) &&
                  !((std::same_as<std::remove_cvref_t<Slices>, Physics::SurfaceMaterial> || ...) &&
                    (std::same_as<std::remove_cvref_t<Slices>, Physics::PhysicsMaterialID> || ...)))
    [[nodiscard]] auto CreateDynamicBody(const Physics::FixedCompound<Children...>& shape,
                                         const Slices&...                           slices) noexcept
        -> COM::Result<Physics::DynamicBodyID> {
        const auto nodes = shape.MakeNodes();
        return CreateDynamicBody(COM::InChain(Physics::Compound {.children = nodes}, slices...));
    }

    template <Physics::CharacterShape S, Physics::CharacterSlice... Slices>
        requires (!Physics::kIsFixedCompound<S> &&
                  !((std::same_as<std::remove_cvref_t<Slices>, Physics::Pose> || ...) &&
                    (std::same_as<std::remove_cvref_t<Slices>, Physics::CharacterBody> || ...)))
    [[nodiscard]] auto CreateCharacter(const S& shape, const Slices&... slices) noexcept
        -> COM::Result<Physics::CharacterID> {
        return CreateCharacter(COM::InChain(shape, slices...));
    }
    template <typename... Children, Physics::CharacterSlice... Slices>
        requires ((Physics::DynamicCompoundChild<Children> && ...) &&
                  !((std::same_as<std::remove_cvref_t<Slices>, Physics::Pose> || ...) &&
                    (std::same_as<std::remove_cvref_t<Slices>, Physics::CharacterBody> || ...)))
    [[nodiscard]] auto CreateCharacter(const Physics::FixedCompound<Children...>& shape,
                                       const Slices&...                           slices) noexcept
        -> COM::Result<Physics::CharacterID> {
        const auto nodes = shape.MakeNodes();
        return CreateCharacter(COM::InChain(Physics::Compound {.children = nodes}, slices...));
    }

    template <Physics::Constraint C>
    [[nodiscard]] auto CreateConstraint(Physics::BodyID body1, Physics::BodyID body2, const C& desc) noexcept
        -> COM::Result<Physics::TypedConstraintID<std::remove_cvref_t<C>>> {
        const COM::Result<Physics::ConstraintID> created = CreateConstraint(body1, body2, COM::InChain(desc));
        if (!created.HasValue()) return created.Error();
        return Physics::TypedConstraintID<std::remove_cvref_t<C>>::From(created.Value());
    }

    template <Physics::ConvexShape S>
    [[nodiscard]] auto Shapecast(const S& shape, DVec3 position, Quat rotation, FVec3 direction,
                                 float maxDistance = 1000.0F, Physics::BodyID ignore = {}) const noexcept
        -> COM::Result<Physics::ShapeCastResult> {
        return Shapecast(COM::InChain(shape), position, rotation, direction, maxDistance, ignore);
    }

    [[nodiscard]] auto BodiesInSphereView(DVec3 center, float radius) const noexcept
        -> COM::Ref<COM::IArrayView<Physics::BodyID>> {
        return COM::AdoptArrayView<Physics::BodyID>(QueryBodiesInSphere(center, radius));
    }

    [[nodiscard]] auto BodiesInSphere(DVec3 center, float radius) const -> std::vector<Physics::BodyID> {
        return COM::CollectArrayView<Physics::BodyID>(QueryBodiesInSphere(center, radius));
    }

    template <Physics::ConvexShape S>
    [[nodiscard]] auto Overlap(const S& shape, DVec3 position, Quat rotation = Quat::Identity()) const
        -> std::expected<std::vector<Physics::BodyID>, COM::Error> {
        const auto chain = COM::InChain(shape);
        return COM::CollectArrayView<Physics::BodyID>(Overlap(static_cast<const COM::ChainInNode*>(chain), position, rotation));
    }

    [[nodiscard]] auto ContactEventsView() const noexcept -> COM::Ref<COM::IArrayView<Physics::ContactEvent>> {
        return COM::AdoptArrayView<Physics::ContactEvent>(ReadContactEvents());
    }

    [[nodiscard]] auto ContactEvents() const -> std::vector<Physics::ContactEvent> {
        return COM::CollectArrayView<Physics::ContactEvent>(ReadContactEvents());
    }

    [[nodiscard]] auto TriggerEventsView() const noexcept -> COM::Ref<COM::IArrayView<TriggerEvent>> {
        return COM::AdoptArrayView<TriggerEvent>(ReadTriggerEvents());
    }

    [[nodiscard]] auto TriggerEvents() const -> std::vector<TriggerEvent> {
        return COM::CollectArrayView<TriggerEvent>(ReadTriggerEvents());
    }

protected:
    ~ISimulation() = default;
};

static_assert(COM::AuditInterfaceABI<ISimulation>(), "ISimulation violates the COM ABI rules.");

} // namespace ZHLN

namespace ZHLN::COM {

template <>
struct InterfaceContract<ISimulation> {
    [[nodiscard]] static consteval auto Hash() noexcept -> uint64_t {
        return CombinedContractHash<
            ISimulation,
            IArrayView<Physics::BodyID>,
            IArrayView<Physics::ContactEvent>,
            IArrayView<TriggerEvent>>();
    }
};

} // namespace ZHLN::COM
