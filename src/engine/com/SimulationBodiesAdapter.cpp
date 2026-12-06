// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "EngineCOM.hpp"

#include <Zahlen/Physics/PhysicsShapes.hpp>
#include <Zahlen/Physics/PhysicsValues.hpp>
#include <core/ErrorBridge.hpp>
#include <physics/Physics.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <type_traits>
#include <variant>

namespace ZHLN::COM {

namespace {

// Parses one shape node of a creation chain into `built`, applying the
// validation the creation path used to perform inline. Exactly one
// shape node must succeed across the whole chain (checked by the caller);
// CollisionShapeID presence in ShapeCache is checked after dispatch.
template <typename NodeT>
[[nodiscard]] auto ParseShapeNode(const NodeT& node, std::optional<Physics::ShapeVariant>& built) -> Result<void> {
    if constexpr (std::is_same_v<NodeT, Physics::Box>) {
        if (node.halfExtents.x <= 0.0F || node.halfExtents.y <= 0.0F || node.halfExtents.z <= 0.0F) {
            return Error::InvalidArgument;
        }
        built = node;
    } else if constexpr (std::is_same_v<NodeT, Physics::Sphere>) {
        if (node.radius <= 0.0F) return Error::InvalidArgument;
        built = node;
    } else if constexpr (std::is_same_v<NodeT, Physics::Capsule>) {
        if (node.halfHeight <= 0.0F || node.radius <= 0.0F) return Error::InvalidArgument;
        built = node;
    } else if constexpr (std::is_same_v<NodeT, Physics::Cylinder>) {
        if (node.halfHeight <= 0.0F || node.radius <= 0.0F) return Error::InvalidArgument;
        built = node;
    } else if constexpr (std::is_same_v<NodeT, Physics::Plane>) {
        built = node;
    } else if constexpr (std::is_same_v<NodeT, Physics::TriangleMesh>) {
        if (node.vertices.size < 3U || node.indices.size < 3U || (node.indices.size % 3U) != 0U) {
            return Error::InvalidArgument;
        }
        for (const uint32_t index: node.indices) {
            if (index >= node.vertices.size) return Error::InvalidArgument;
        }
        built = node;
    } else if constexpr (std::is_same_v<NodeT, Physics::CollisionShapeID>) {
        if (!node.IsValid()) return Error::InvalidArgument;
        built = node;
    } else if constexpr (std::is_same_v<NodeT, Physics::HeightField>) {
        if (node.sampleCount < 2U || node.worldSize <= 0.0F) return Error::InvalidArgument;
        const size_t totalSamples = static_cast<size_t>(node.sampleCount) * node.sampleCount;
        if (node.heights.size < totalSamples) return Error::InvalidArgument;
        built = node;
    } else if constexpr (std::is_same_v<NodeT, Physics::Compound>) {
        // Children are validated by the caller's role policy
        // (ValidateCompound at the dispatch visit), not here: this parser
        // only knows the node arrived as a Compound.
        built = node;
    }
    return Success;
}


[[nodiscard]] auto VerifyCompoundMeshShapes(
    const Physics::Compound& compound, const PhysicsContext& physics, uint32_t depth = 0U
) noexcept -> Result<void> {
    if (depth >= Physics::kMaxCompoundDepth) return Error::InvalidArgument;
    for (size_t index = 0; index < compound.children.size; ++index) {
        Result<void> childRes = Success;
        (void)Physics::VisitCompoundChild<Physics::CollisionShapeID, Physics::Compound>(
            compound.children[index], [&]<typename S>(const Physics::Placed<S>& child) {
                if constexpr (std::is_same_v<S, Physics::CollisionShapeID>) {
                    if (!physics.HasTriangleMeshShape(child.shape)) {
                        childRes = Error::AssetNotCached;
                    }
                } else if constexpr (std::is_same_v<S, Physics::Compound>) {
                    childRes = VerifyCompoundMeshShapes(child.shape, physics, depth + 1U);
                }
            });
        if (!childRes.HasValue()) return childRes;
    }
    return Success;
}

} // namespace

Result<Physics::StaticBodyID> Engine::CreateStaticBodyRaw(const ChainInNode* shapeChain) noexcept {
    if (shapeChain == nullptr) return Error::NullArgument;

    Physics::Pose                        pose {};
    Physics::BodyModifiers               mods {};
    uint32_t                             shapeNodeCount = 0;
    std::optional<Physics::ShapeVariant> builtShape;

    const Result<void> chainRes =
        DispatchInChain<Physics::Box, Physics::Sphere, Physics::Capsule, Physics::Cylinder, Physics::Plane,
                        Physics::TriangleMesh, Physics::CollisionShapeID, Physics::HeightField, Physics::Compound,
                        Physics::Pose, Physics::SurfaceMaterial, Physics::PhysicsMaterialID,
                        Physics::CollisionFilter, Physics::MovingBroadphase, Physics::Sensor>(
            shapeChain, [&]<typename NodeT>(const NodeT& node) -> Result<void> {
                if constexpr (std::is_same_v<NodeT, Physics::Pose>) {
                    pose = node;
                } else if constexpr (std::is_same_v<NodeT, Physics::SurfaceMaterial>) {
                    if (mods.hasMaterialID) return Error::DuplicateExtension;
                    mods.surface    = node;
                    mods.hasSurface = true;
                } else if constexpr (std::is_same_v<NodeT, Physics::PhysicsMaterialID>) {
                    if (mods.hasSurface) return Error::DuplicateExtension;
                    mods.materialID    = node;
                    mods.hasMaterialID = true;
                } else if constexpr (std::is_same_v<NodeT, Physics::CollisionFilter>) {
                    mods.filter = node;
                } else if constexpr (std::is_same_v<NodeT, Physics::MovingBroadphase>) {
                    mods.movingBroadphase = true;
                } else if constexpr (std::is_same_v<NodeT, Physics::Sensor>) {
                    mods.isSensor           = true;
                    mods.detectStaticBodies = node.detectStaticBodies;
                } else {
                    ++shapeNodeCount;
                    return ParseShapeNode(node, builtShape);
                }
                return Success;
            });
    if (!chainRes.HasValue()) return ToComError(chainRes.Error());
    if (shapeNodeCount != 1U || !builtShape.has_value()) return Error::InvalidArgument;
    if (auto* meshShape = std::get_if<Physics::CollisionShapeID>(&*builtShape); meshShape != nullptr &&
        !Sim().HasTriangleMeshShape(*meshShape)) {
        return Error::AssetNotCached;
    }

    return std::visit(
        [&]<typename S>(const S& shape) -> Result<Physics::StaticBodyID> {
            if constexpr (Physics::StaticShape<S>) {
                if constexpr (std::is_same_v<S, Physics::Compound>) {
                    if (!Physics::ValidateCompound<Physics::Box, Physics::Sphere, Physics::Capsule,
                                                  Physics::Cylinder, Physics::Plane, Physics::TriangleMesh,
                                                  Physics::CollisionShapeID, Physics::Compound>(shape)) {
                        return Error::InvalidArgument;
                    }
                    const auto assetCheck = VerifyCompoundMeshShapes(shape, Sim());
                    if (!assetCheck.HasValue()) return ToComError(assetCheck.Error());
                }
                const auto created = Sim().CreateStaticBody(shape, pose, mods);
                if (created == Physics::StaticBodyID {}) return Error::InvalidArgument;
                return created;
            } else {
                return Error::InvalidArgument;
            }
        },
        *builtShape
    );
}

Result<Physics::KinematicBodyID> Engine::CreateKinematicBodyRaw(const ChainInNode* shapeChain) noexcept {
    if (shapeChain == nullptr) return Error::NullArgument;

    Physics::Pose                        pose {};
    Physics::BodyModifiers               mods {};
    uint32_t                             shapeNodeCount = 0;
    std::optional<Physics::ShapeVariant> builtShape;

    const Result<void> chainRes =
        DispatchInChain<Physics::Box, Physics::Sphere, Physics::Capsule, Physics::Cylinder, Physics::Compound,
                        Physics::Pose, Physics::SurfaceMaterial, Physics::PhysicsMaterialID,
                        Physics::CollisionFilter, Physics::Sensor>(
            shapeChain, [&]<typename NodeT>(const NodeT& node) -> Result<void> {
                if constexpr (std::is_same_v<NodeT, Physics::Pose>) {
                    pose = node;
                } else if constexpr (std::is_same_v<NodeT, Physics::SurfaceMaterial>) {
                    if (mods.hasMaterialID) return Error::DuplicateExtension;
                    mods.surface    = node;
                    mods.hasSurface = true;
                } else if constexpr (std::is_same_v<NodeT, Physics::PhysicsMaterialID>) {
                    if (mods.hasSurface) return Error::DuplicateExtension;
                    mods.materialID    = node;
                    mods.hasMaterialID = true;
                } else if constexpr (std::is_same_v<NodeT, Physics::CollisionFilter>) {
                    mods.filter = node;
                } else if constexpr (std::is_same_v<NodeT, Physics::Sensor>) {
                    mods.isSensor           = true;
                    mods.detectStaticBodies = node.detectStaticBodies;
                } else {
                    ++shapeNodeCount;
                    return ParseShapeNode(node, builtShape);
                }
                return Success;
            });
    if (!chainRes.HasValue()) return ToComError(chainRes.Error());
    if (shapeNodeCount != 1U || !builtShape.has_value()) return Error::InvalidArgument;

    return std::visit(
        [&]<typename S>(const S& shape) -> Result<Physics::KinematicBodyID> {
            if constexpr (Physics::DynamicShape<S>) {
                if constexpr (std::is_same_v<S, Physics::Compound>) {
                    if (!Physics::ValidateCompound<Physics::Box, Physics::Sphere, Physics::Capsule,
                                                  Physics::Cylinder, Physics::Compound>(shape)) {
                        return Error::InvalidArgument;
                    }
                }
                const auto created = Sim().CreateKinematicBody(shape, pose, mods);
                if (created == Physics::KinematicBodyID {}) return Error::InvalidArgument;
                return created;
            } else {
                return Error::InvalidArgument;
            }
        },
        *builtShape
    );
}

Result<Physics::DynamicBodyID> Engine::CreateDynamicBodyRaw(const ChainInNode* shapeChain) noexcept {
    if (shapeChain == nullptr) return Error::NullArgument;

    Physics::Pose                        pose {};
    Physics::DynamicMotion               motion {};
    Physics::BodyModifiers               mods {};
    uint32_t                             shapeNodeCount = 0;
    std::optional<Physics::ShapeVariant> builtShape;

    const Result<void> chainRes =
        DispatchInChain<Physics::Box, Physics::Sphere, Physics::Capsule, Physics::Cylinder, Physics::Compound,
                        Physics::Pose, Physics::DynamicMotion, Physics::SurfaceMaterial, Physics::PhysicsMaterialID,
                        Physics::CollisionFilter, Physics::Sensor>(
            shapeChain, [&]<typename NodeT>(const NodeT& node) -> Result<void> {
                if constexpr (std::is_same_v<NodeT, Physics::Pose>) {
                    pose = node;
                } else if constexpr (std::is_same_v<NodeT, Physics::DynamicMotion>) {
                    motion = node;
                } else if constexpr (std::is_same_v<NodeT, Physics::SurfaceMaterial>) {
                    if (mods.hasMaterialID) return Error::DuplicateExtension;
                    mods.surface    = node;
                    mods.hasSurface = true;
                } else if constexpr (std::is_same_v<NodeT, Physics::PhysicsMaterialID>) {
                    if (mods.hasSurface) return Error::DuplicateExtension;
                    mods.materialID    = node;
                    mods.hasMaterialID = true;
                } else if constexpr (std::is_same_v<NodeT, Physics::CollisionFilter>) {
                    mods.filter = node;
                } else if constexpr (std::is_same_v<NodeT, Physics::Sensor>) {
                    mods.isSensor           = true;
                    mods.detectStaticBodies = node.detectStaticBodies;
                } else {
                    ++shapeNodeCount;
                    return ParseShapeNode(node, builtShape);
                }
                return Success;
            });
    if (!chainRes.HasValue()) return ToComError(chainRes.Error());
    if (shapeNodeCount != 1U || !builtShape.has_value()) return Error::InvalidArgument;

    return std::visit(
        [&]<typename S>(const S& shape) -> Result<Physics::DynamicBodyID> {
            if constexpr (Physics::DynamicShape<S>) {
                if constexpr (std::is_same_v<S, Physics::Compound>) {
                    if (!Physics::ValidateCompound<Physics::Box, Physics::Sphere, Physics::Capsule,
                                                  Physics::Cylinder, Physics::Compound>(shape)) {
                        return Error::InvalidArgument;
                    }
                }
                const auto created = Sim().CreateDynamicBody(shape, pose, motion, mods);
                if (created == Physics::DynamicBodyID {}) return Error::InvalidArgument;
                return created;
            } else {
                return Error::InvalidArgument;
            }
        },
        *builtShape
    );
}

Result<Physics::CharacterID> Engine::CreateCharacterRaw(const ChainInNode* shapeChain) noexcept {
    if (shapeChain == nullptr) {
        // Historical default: capsule hull at the origin.
        const auto created = Sim().CreateCharacter(
            Physics::Capsule {.halfHeight = 0.5F, .radius = 0.3F}, Physics::CharacterBody {}, Physics::BodyModifiers {});
        if (created == Physics::CharacterID {}) return Error::InvalidArgument;
        return created;
    }

    Physics::CharacterBody               role {};
    Physics::BodyModifiers               mods {};
    bool                                 sawPose = false;
    bool                                 sawRole = false;
    uint32_t                             shapeNodeCount = 0;
    std::optional<Physics::ShapeVariant> builtShape;

    const Result<void> chainRes =
        DispatchInChain<Physics::Box, Physics::Sphere, Physics::Capsule, Physics::Cylinder, Physics::Compound,
                        Physics::Pose, Physics::CharacterBody, Physics::CollisionFilter>(
            shapeChain, [&]<typename NodeT>(const NodeT& node) -> Result<void> {
                if constexpr (std::is_same_v<NodeT, Physics::Pose>) {
                    if (sawRole) return Error::DuplicateExtension;
                    sawPose       = true;
                    role.position = node.position;
                } else if constexpr (std::is_same_v<NodeT, Physics::CharacterBody>) {
                    if (sawPose) return Error::DuplicateExtension;
                    sawRole = true;
                    role    = node;
                } else if constexpr (std::is_same_v<NodeT, Physics::CollisionFilter>) {
                    mods.filter = node;
                } else {
                    ++shapeNodeCount;
                    return ParseShapeNode(node, builtShape);
                }
                return Success;
            });
    if (!chainRes.HasValue()) return ToComError(chainRes.Error());
    if (shapeNodeCount != 1U || !builtShape.has_value()) return Error::InvalidArgument;

    return std::visit(
        [&]<typename S>(const S& shape) -> Result<Physics::CharacterID> {
            if constexpr (Physics::CharacterShape<S>) {
                if constexpr (std::is_same_v<S, Physics::Compound>) {
                    if (!Physics::ValidateCompound<Physics::Box, Physics::Sphere, Physics::Capsule,
                                                  Physics::Cylinder, Physics::Compound>(shape)) {
                        return Error::InvalidArgument;
                    }
                }
                const auto created = Sim().CreateCharacter(shape, role, mods);
                if (created == Physics::CharacterID {}) return Error::InvalidArgument;
                return created;
            } else {
                return Error::InvalidArgument;
            }
        },
        *builtShape
    );
}

} // namespace ZHLN::COM
