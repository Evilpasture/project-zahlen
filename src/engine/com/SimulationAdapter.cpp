// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "EngineCOM.hpp"
#include "SimulationTriggerBridge.hpp"

#include <Zahlen/Math/Math3D.hpp>
#include <Zahlen/Physics/PhysicsShapes.hpp>
#include <Zahlen/Physics/PhysicsValues.hpp>
#include <core/ErrorBridge.hpp>
#include <engine/PoseUploads.hpp>
#include <physics/Physics.hpp>

#include <cmath>
#include <cstdint>
#include <optional>
#include <span>
#include <type_traits>
#include <vector>

namespace ZHLN::COM {

namespace {

[[nodiscard]] auto ParseConvexShapeChain(const ChainInNode* shapeChain) noexcept -> Result<Physics::ConvexShapeVariant> {
    if (shapeChain == nullptr) return Error::NullArgument;

    uint32_t                                   shapeNodeCount = 0;
    std::optional<Physics::ConvexShapeVariant> built;

    const Result<void> chainRes = DispatchInChain<Physics::Box, Physics::Sphere, Physics::Capsule, Physics::Cylinder>(
        shapeChain, [&]<typename NodeT>(const NodeT& node) -> Result<void> {
            ++shapeNodeCount;
            if constexpr (std::is_same_v<NodeT, Physics::Box>) {
                if (!(node.halfExtents.x > 0.0F) || !(node.halfExtents.y > 0.0F) || !(node.halfExtents.z > 0.0F) ||
                    !std::isfinite(node.halfExtents.x) || !std::isfinite(node.halfExtents.y) ||
                    !std::isfinite(node.halfExtents.z)) {
                    return Error::InvalidArgument;
                }
                built = node;
            } else if constexpr (std::is_same_v<NodeT, Physics::Sphere>) {
                if (!(node.radius > 0.0F) || !std::isfinite(node.radius)) return Error::InvalidArgument;
                built = node;
            } else if constexpr (std::is_same_v<NodeT, Physics::Capsule> || std::is_same_v<NodeT, Physics::Cylinder>) {
                if (!(node.halfHeight > 0.0F) || !(node.radius > 0.0F) ||
                    !std::isfinite(node.halfHeight) || !std::isfinite(node.radius)) {
                    return Error::InvalidArgument;
                }
                built = node;
            }
            return Success;
        });
    if (!chainRes.HasValue()) return ToComError(chainRes.Error());
    if (shapeNodeCount != 1U || !built.has_value()) return Error::InvalidArgument;
    return *built;
}

[[nodiscard]] auto ParseConstraintChain(const ChainInNode* constraintChain) noexcept -> Result<Physics::ConstraintVariant> {
    if (constraintChain == nullptr) return Error::NullArgument;

    uint32_t                                  nodeCount = 0;
    std::optional<Physics::ConstraintVariant> built;

    const Result<void> chainRes = DispatchInChain<
        Physics::FixedConstraint, Physics::PointConstraint, Physics::DistanceConstraint,
        Physics::HingeConstraint, Physics::SliderConstraint, Physics::ConeConstraint>(
        constraintChain, [&]<typename NodeT>(const NodeT& node) -> Result<void> {
            ++nodeCount;
            if constexpr (std::is_same_v<NodeT, Physics::DistanceConstraint>) {
                if (node.minDistance < 0.0F || node.maxDistance < node.minDistance ||
                    !std::isfinite(node.minDistance) || !std::isfinite(node.maxDistance)) {
                    return Error::InvalidArgument;
                }
            } else if constexpr (std::is_same_v<NodeT, Physics::HingeConstraint>) {
                if (node.limitEnabled && (node.minAngle.value > node.maxAngle.value ||
                                          !std::isfinite(node.minAngle.value) || !std::isfinite(node.maxAngle.value))) {
                    return Error::InvalidArgument;
                }
            } else if constexpr (std::is_same_v<NodeT, Physics::SliderConstraint>) {
                if (node.limitEnabled && (node.minPosition > node.maxPosition ||
                                          !std::isfinite(node.minPosition) || !std::isfinite(node.maxPosition))) {
                    return Error::InvalidArgument;
                }
            } else if constexpr (std::is_same_v<NodeT, Physics::ConeConstraint>) {
                if (node.halfAngle.value < 0.0F || !std::isfinite(node.halfAngle.value)) {
                    return Error::InvalidArgument;
                }
            }
            built = node;
            return Success;
        });
    if (!chainRes.HasValue()) return ToComError(chainRes.Error());
    if (nodeCount != 1U || !built.has_value()) return Error::InvalidArgument;
    return *built;
}


} // namespace

// ------------------------------------------------------------ ISimulation
Result<Physics::CollisionShapeID> EngineCOM::CreateTriangleMeshShape(
 Span<const FVec3> vertices, Span<const uint32_t> indices
 ) noexcept {
    if (!Valid(vertices) || !Valid(indices)) return Error::NullArgument;
    const auto id = Sim().CreateTriangleMeshShape(
        std::span<const FVec3>(vertices.data, vertices.size),
        std::span<const uint32_t>(indices.data, indices.size)
    );
    if (!id.IsValid()) return Error::InvalidArgument;
    return id;
}

bool EngineCOM::HasTriangleMeshShape(Physics::CollisionShapeID id) const noexcept {
    return Sim().HasTriangleMeshShape(id);
}

void EngineCOM::DestroyTriangleMeshShape(Physics::CollisionShapeID id) noexcept {
    Sim().DestroyTriangleMeshShape(id);
}

Physics::RaycastResult EngineCOM::Raycast(DVec3 origin, FVec3 direction, float maxDistance,
 Physics::BodyID ignore) const noexcept {
    return Sim().Raycast(origin, direction, maxDistance, ignore);
}

Result<Physics::ShapeCastResult> EngineCOM::Shapecast(
 const ChainInNode* shapeChain, DVec3 position, Quat rotation, FVec3 direction, float maxDistance,
 Physics::BodyID ignore
 ) const noexcept {
    const auto parsed = ParseConvexShapeChain(shapeChain);
    if (!parsed.HasValue()) return ToComError(parsed.Error());
    if (!(maxDistance > 0.0F) || !std::isfinite(maxDistance)) return Error::InvalidArgument;
    return Sim().ShapecastVariant(parsed.Value(), position, rotation, direction, maxDistance, ignore);
}

// The facade's std::vector is built and destroyed entirely inside this
// library; what crosses is scalars into the caller's own storage.
IArrayView<Physics::BodyID>* EngineCOM::QueryBodiesInSphere(DVec3 center, float radius) const noexcept {
    return MakeArrayView<Physics::BodyID>(Sim().OverlapSphere(center, radius));
}

Result<IArrayView<Physics::BodyID>*> EngineCOM::Overlap(
 const ChainInNode* shapeChain, DVec3 position, Quat rotation
 ) const noexcept {
    const auto parsed = ParseConvexShapeChain(shapeChain);
    if (!parsed.HasValue()) return ToComError(parsed.Error());
    return MakeArrayView<Physics::BodyID>(Sim().OverlapVariant(parsed.Value(), position, rotation));
}

Option<DVec3> EngineCOM::BodyPosition(Physics::BodyID body) const noexcept {
    const std::optional<DVec3> found = Sim().BodyPosition(body);
    if (!found.has_value()) return std::nullopt;
    return *found;
}

Option<Physics::BodyStateSnapshot> EngineCOM::BodyState(Physics::BodyID body) const noexcept {
    const std::optional<Physics::BodyStateSnapshot> found = Sim().BodyState(body);
    if (!found.has_value()) return std::nullopt;
    return *found;
}

Option<FVec3> EngineCOM::BodyLinearVelocity(Physics::BodyID body) const noexcept {
    const std::optional<FVec3> found = Sim().BodyLinearVelocity(body);
    if (!found.has_value()) return std::nullopt;
    return *found;
}

float EngineCOM::CharacterGroundOffset(Physics::CharacterID body) const noexcept {
    return Sim().GetCharacterGroundOffset(body);
}

FVec3 EngineCOM::CharacterVelocity(Physics::CharacterID body) const noexcept {
    return Sim().CharacterVelocity(body);
}

bool EngineCOM::IsCharacterOnGround(Physics::CharacterID body) const noexcept {
    return Sim().IsCharacterOnGround(body);
}

bool EngineCOM::IsBodyDynamic(Physics::BodyID body) const noexcept {
    return Sim().IsBodyDynamic(body);
}

Option<Physics::DynamicBodyID> EngineCOM::AsDynamic(Physics::BodyID body) const noexcept {
    const std::optional<Physics::DynamicBodyID> found = Sim().AsDynamic(body);
    if (!found.has_value()) return std::nullopt;
    return *found;
}

Option<Physics::KinematicBodyID> EngineCOM::AsKinematic(Physics::BodyID body) const noexcept {
    const std::optional<Physics::KinematicBodyID> found = Sim().AsKinematic(body);
    if (!found.has_value()) return std::nullopt;
    return *found;
}

Option<Physics::CharacterID> EngineCOM::AsCharacter(Physics::BodyID body) const noexcept {
    const std::optional<Physics::CharacterID> found = Sim().AsCharacter(body);
    if (!found.has_value()) return std::nullopt;
    return *found;
}

void EngineCOM::AddImpulse(Physics::DynamicBodyID body, FVec3 impulse) noexcept {
    Sim().AddImpulse(body, impulse);
}

void EngineCOM::SetVelocity(Physics::DynamicBodyID body, FVec3 velocity) noexcept {
    Sim().SetVelocity(body, velocity);
}

void EngineCOM::SetVelocity(Physics::CharacterID body, FVec3 velocity) noexcept {
    Sim().SetVelocity(body, velocity);
}

void EngineCOM::SetPose(Physics::KinematicBodyID body, DVec3 position, Quat rotation) noexcept {
    Sim().SetPose(body, position, rotation);
}

void EngineCOM::SetPose(Physics::CharacterID body, DVec3 position) noexcept {
    Sim().SetPose(body, position);
}

Result<Physics::ConstraintID> EngineCOM::CreateConstraint(
 Physics::BodyID body1, Physics::BodyID body2, const ChainInNode* constraintChain
 ) noexcept {
    const auto parsed = ParseConstraintChain(constraintChain);
    if (!parsed.HasValue()) return ToComError(parsed.Error());
    if (body1 == Physics::BodyID {} || body2 == Physics::BodyID {} || body1 == body2) {
        return Error::InvalidArgument;
    }
    const auto created = Sim().CreateConstraintVariant(body1, body2, parsed.Value());
    if (created == Physics::ConstraintID {}) return Error::InvalidArgument;
    return created;
}

void EngineCOM::SetTargetAngle(Physics::HingeConstraintID constraint, RadF angle) noexcept {
    Sim().SetTargetAngle(constraint, angle);
}

void EngineCOM::SetTargetPosition(Physics::SliderConstraintID constraint, float position) noexcept {
    Sim().SetTargetPosition(constraint, position);
}

void EngineCOM::SetCollisionFilter(Physics::BodyID body, Physics::CollisionFilter filter) noexcept {
    Sim().SetCollisionFilter(body, filter);
}

Physics::PhysicsMaterialID EngineCOM::RegisterMaterial(Physics::SurfaceMaterial material) noexcept {
    return Sim().RegisterMaterial(material);
}

void EngineCOM::DestroyBody(Physics::BodyID body) noexcept {
    Sim().DestroyBody(body);
}

void EngineCOM::DestroyBodies(Span<const Physics::BodyID> bodies) noexcept {
    Sim().DestroyBodies(std::span<const Physics::BodyID>(bodies));
}

void EngineCOM::QueueKinematicPose(uint32_t jointOffset, Span<const Mat4x4> modelJoints) noexcept {
    if (modelJoints.data == nullptr || modelJoints.size == 0) return;
    m_engine->PushKinematicPose(jointOffset, std::span<const Mat4x4> {modelJoints.data, modelJoints.size});
}

void EngineCOM::DestroyRagdolls(Span<const Physics::RagdollID> ragdolls) noexcept {
    Sim().DestroyRagdolls(std::span<const Physics::RagdollID>(ragdolls));
}

void EngineCOM::ClearMeshShapeCache() noexcept {
    Sim().ClearMeshShapeCache();
}

void EngineCOM::Step(float deltaTime) noexcept {
    Sim().ClearContactEvents();
    Sim().Step(deltaTime);
}

Physics::DebugDrawData EngineCOM::DebugGeometry(bool shapes, bool constraints, bool wireframe) noexcept {
    return Sim().GetDebugDrawData(shapes, constraints, wireframe);
}

bool EngineCOM::IsSensor(Physics::BodyID body) const noexcept {
    return Sim().IsSensor(body);
}

Entity EngineCOM::EntityForBody(Physics::BodyID body) const noexcept {
    return SimulationTriggerBridge::ResolveBodyEntity(m_engine->Registry(), body);
}

IArrayView<Physics::ContactEvent>* EngineCOM::ReadContactEvents() const noexcept {
    const uint32_t count = Sim().CopyContactEvents(nullptr, 0U);
    if (count == 0U) return MakeEmptyArrayView<Physics::ContactEvent>();
    std::vector<Physics::ContactEvent> out(count);
    out.resize(Sim().CopyContactEvents(out.data(), count));
    return MakeArrayView<Physics::ContactEvent>(std::move(out));
}

IArrayView<TriggerEvent>* EngineCOM::ReadTriggerEvents() const noexcept {
    return SimulationTriggerBridge::CollectSimulationTriggerEvents(Sim(), m_engine->Registry());
}

} // namespace ZHLN::COM
