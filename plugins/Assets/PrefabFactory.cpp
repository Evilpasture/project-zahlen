// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "PrefabFactory.hpp"
#include <Zahlen/Core/Defer.hpp>
#include <Zahlen/Core/Hash.hpp>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include <Zahlen/Math/Quat.hpp>
#include <Zahlen/Math/Transform.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/Math/Vec4.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <variant>
#include <vector>

namespace ZHLN::Assets {

namespace {

[[nodiscard]] auto SpawnLocalTransform(const SpawnParams& params) -> Components::TransformComponent {
    return {
        .position = {static_cast<float>(params.position.x), static_cast<float>(params.position.y), static_cast<float>(params.position.z)},
        .rotation = params.rotation,
        .scale    = params.scale,
    };
}

[[nodiscard]] auto SpawnMatrix(const SpawnParams& params) -> Mat4x4 {
    const auto transform = SpawnLocalTransform(params);
    return ComposeTransform(transform.position, transform.rotation, transform.scale);
}

auto SpawnPrefabRoot(IEntities& entities, std::string_view vPath, const SpawnParams& params) -> Entity {
    const Entity root     = entities.CreateEntity();
    const Mat4x4 localMat = SpawnMatrix(params);
    entities.Attach(root, SpawnLocalTransform(params));
    entities.Attach(root, Components::WorldTransformComponent {.world = localMat, .previous = localMat});
    entities.Attach(root, Components::NameComponent {.name = String64("Root_" + std::string(vPath))});
    return root;
}

auto GetNodeLogicalTransform(const ModelPrefab& prefab, int32_t nodeIndex) -> Mat4x4 {
    if (nodeIndex < 0) return Mat4x4::Identity();
    Mat4x4  matrix    = prefab.nodes[nodeIndex].localTransform;
    int32_t parentIdx = prefab.nodes[nodeIndex].parentIndex;
    while (parentIdx >= 0) {
        matrix    = prefab.nodes[parentIdx].localTransform * matrix;
        parentIdx = prefab.nodes[parentIdx].parentIndex;
    }
    return matrix;
}

struct PreparedPart {
    FVec3                translation {};
    Quat                 rotation = Quat::Identity();
    FVec3                scale {};
    const ModelCollider* shape = nullptr;
};

auto PreparePrefabParts(const ModelPrefab& prefab, const Mat4x4& baseTransform, bool createPhysics, bool useBoxColliders)
    -> std::vector<PreparedPart> {
    std::vector<PreparedPart> prepared(prefab.parts.size());
    for (size_t i = 0; i < prefab.parts.size(); ++i) {
        const auto& part = prefab.parts[i];
        auto&       prep = prepared[i];

        const Mat4x4 nodeWorld  = GetNodeLogicalTransform(prefab, part.nodeIndex);
        const Mat4x4 finalLocal = baseTransform * nodeWorld * part.localTransform;
        const auto   trs        = DecomposeTransform(finalLocal);

        prep.scale       = trs.scale;
        prep.rotation    = trs.rotation;
        prep.translation = trs.translation;

        if (createPhysics) {
            const ModelCollider& shape = useBoxColliders ? part.boxCollider : part.meshCollider;
            if (!std::holds_alternative<std::monostate>(shape)) {
                prep.shape = &shape;
            }
        }
    }
    return prepared;
}

template <typename ShapeT>
auto AttachPhysicsBody(
    ISimulation&   simulation,
    IEntities&     entities,
    Entity              entity,
    const ShapeT&       shape,
    const PreparedPart& prep,
    const SpawnParams&  params
) noexcept -> bool {
    const Physics::Pose pose {
        .position = prep.translation.Cast<double>(),
        .rotation = prep.rotation,
        .scale    = prep.scale,
    };

    // Prepend shape + pose directly in front of the forwarded modifier headers
    // (whose payload pointers still refer to the caller's synchronous chain).
    std::array<COM::ChainInNode, 2 + PhysicsModifierChain::kMaxNodes> nodes {};
    nodes[0]       = COM::MakeInNode(shape);
    nodes[1]       = COM::MakeInNode(pose);
    nodes[0].pNext = &nodes[1];
    for (uint8_t i = 0; i < params.physicsModifiers.count; ++i) {
        nodes[2 + i]       = params.physicsModifiers.nodes[i];
        nodes[2 + i].pNext = nullptr;
        nodes[1 + i].pNext = &nodes[2 + i];
    }

    switch (params.bodyRole) {
        case SpawnBodyRole::Visual:
            return false;
        case SpawnBodyRole::Static:
            if constexpr (Physics::StaticShape<ShapeT>) {
                const auto body = simulation.CreateStaticBody(nodes.data());
                if (body.HasValue() && body.Value() != Physics::StaticBodyID {}) {
                    if (params.physicsModifiers.isSensor) {
                        entities.Attach(entity, Components::SensorComponent {.bodyID = body.Value()});
                    } else {
                        entities.Attach(entity, Components::StaticBodyComponent {.bodyID = body.Value()});
                    }
                    return true;
                }
            }
            return false;
        case SpawnBodyRole::Kinematic:
            if constexpr (Physics::DynamicShape<ShapeT>) {
                const auto body = simulation.CreateKinematicBody(nodes.data());
                if (body.HasValue() && body.Value() != Physics::KinematicBodyID {}) {
                    entities.Attach(entity, Components::KinematicBodyComponent {.bodyID = body.Value()});
                    return true;
                }
            }
            return false;
        case SpawnBodyRole::Dynamic:
            if constexpr (Physics::DynamicShape<ShapeT>) {
                const auto body = simulation.CreateDynamicBody(nodes.data());
                if (body.HasValue() && body.Value() != Physics::DynamicBodyID {}) {
                    entities.Attach(entity, Components::DynamicBodyComponent {.bodyID = body.Value()});
                    return true;
                }
            }
            return false;
    }
    return false;
}

auto InstantiateMeshPart(
    IGraphicsDevice&                  graphics,
    IEntities&                        entities,
    ISimulation&                      simulation,
    const ModelPrefab&                     prefab,
    const ModelPart&                       part,
    const PreparedPart&                    prep,
    const SpawnParams&                     params,
    Entity                                 rootEntity,
    std::unordered_map<int32_t, uint32_t>& allocatedSkeletons
) -> Entity {
    const Mat4x4 baseTransform = SpawnMatrix(params);

    const bool hasOverride = params.materialOverrideAsset.IsValid();
    const MaterialID matAsset = hasOverride ? params.materialOverrideAsset : part.materialAsset;
    const CachedMaterialTraits& activeTraits =
        (hasOverride && params.materialOverrideTraits.hasMaterial) ? params.materialOverrideTraits : part.materialTraits;

    uint32_t assignedJointOffset = 0;
    if (part.isSkinned && params.isAnimated && part.skeletonIndex >= 0) {
        const auto it = allocatedSkeletons.find(part.skeletonIndex);
        if (it != allocatedSkeletons.end()) {
            assignedJointOffset = it->second;
        } else {
            const auto allocated =
                graphics.AllocateJoints(static_cast<uint32_t>(prefab.skeletons[part.skeletonIndex].joints.size()));
            if (!allocated.HasValue()) {
                return Entity {};
            }
            assignedJointOffset                    = allocated.Value();
            allocatedSkeletons[part.skeletonIndex] = assignedJointOffset;
        }
    }

    const Entity e = entities.CreateEntity();
    DrawFlags flags = DrawFlags::None;
    flags |= part.drawFlags;
    flags |= params.drawFlags;
    if (part.isSkinned && params.isAnimated) {
        flags |= DrawFlags::Skinned;
    }
    if (activeTraits.forwardOnly) {
        flags |= DrawFlags::ExcludeFromTLAS;
    }

    const Mat4x4 worldMat = ComposeTransform(prep.translation, prep.rotation, prep.scale);

    bool hasPhysicsBody = false;
    if (params.HasPhysics() && prep.shape != nullptr) {
        std::vector<COM::ChainInNode> compoundNodes;
        hasPhysicsBody = std::visit(
            [&](const auto& collider) -> bool {
                using C = std::remove_cvref_t<decltype(collider)>;
                if constexpr (std::is_same_v<C, std::monostate>) {
                    return false;
                } else if constexpr (std::is_same_v<C, Physics::CollisionShapeID>) {
                    if (!collider.IsValid()) return false;
                    return AttachPhysicsBody(simulation, entities, e, collider, prep, params);
                } else if constexpr (std::is_same_v<C, OwnedCompound>) {
                    const Physics::Compound compound = collider.View(compoundNodes);
                    const bool allowed = (params.bodyRole == SpawnBodyRole::Static)
                                             ? Physics::ValidateCompound<
                                                   Physics::Box, Physics::Sphere, Physics::Capsule, Physics::Cylinder,
                                                   Physics::Plane, Physics::TriangleMesh, Physics::CollisionShapeID, Physics::Compound>(
                                                   compound)
                                             : Physics::ValidateCompound<Physics::Box, Physics::Sphere, Physics::Capsule,
                                                                         Physics::Cylinder, Physics::Compound>(compound);
                    if (!allowed) return false;
                    return AttachPhysicsBody(simulation, entities, e, compound, prep, params);
                } else {
                    return AttachPhysicsBody(simulation, entities, e, collider, prep, params);
                }
            },
            *prep.shape
        );
    }

    if (hasPhysicsBody) {
        entities.Attach(e, Components::TransformComponent {.position = prep.translation, .rotation = prep.rotation, .scale = prep.scale});
        entities.Attach(e, Components::WorldTransformComponent {.world = worldMat, .previous = worldMat});
    } else if (part.isSkinned && params.isAnimated) {
        entities.Attach(e, Components::TransformComponent {});
        entities.Attach(e, Components::WorldTransformComponent {.world = baseTransform, .previous = baseTransform});
        entities.Attach(e, Components::HierarchyComponent {.parent = rootEntity});
    } else {
        const Mat4x4 nodeLocal = GetNodeLogicalTransform(prefab, part.nodeIndex) * part.localTransform;
        const auto   localTRS  = DecomposeTransform(nodeLocal);
        entities.Attach(e, Components::TransformComponent {.position = localTRS.translation, .rotation = localTRS.rotation, .scale = localTRS.scale});
        entities.Attach(e, Components::WorldTransformComponent {.world = worldMat, .previous = worldMat});
        entities.Attach(e, Components::HierarchyComponent {.parent = rootEntity});
    }

    entities.Attach(e, Components::NameComponent {.name = part.name});
    entities.Attach(
        e, Components::MeshComponent {
               .buffers       = part.mesh,
               .materialAsset = matAsset,
               .cullRadius    = part.boundingRadius,
               .localCenter =
                   {(part.localMax[0] + part.localMin[0]) * 0.5f,
                    (part.localMax[1] + part.localMin[1]) * 0.5f,
                    (part.localMax[2] + part.localMin[2]) * 0.5f},
               .flags     = flags,
               .nodeIndex = part.nodeIndex,
           }
    );

    if (part.isSkinned && params.isAnimated) {
        const auto jointCount = static_cast<uint32_t>(prefab.skeletons[part.skeletonIndex].joints.size());
        entities.Attach(
            e, Components::SkeletalMeshComponent {
                   .jointOffset   = assignedJointOffset,
                   .jointCount    = jointCount,
                   .skeletonIndex = part.skeletonIndex,
               }
        );
    }

    if (part.activeMorphCount > 0) {
        const uint32_t morphDeltaCount = part.activeMorphCount * part.mesh.vertexCount;
        entities.Attach(
            e, Components::MorphTargetComponent {
                   .offset          = part.morphOffset,
                   .morphDeltaCount = morphDeltaCount,
                   .activeCount     = part.activeMorphCount,
                   .weights =
                       {part.defaultMorphWeights[0], part.defaultMorphWeights[1],
                        part.defaultMorphWeights[2], part.defaultMorphWeights[3]},
               }
        );
    }

    return e;
}

auto SpawnEmissiveVPL(
    IEntities&  entities,
    const ModelPart& part,
    Entity           parentEntity,
    float            scaleMult,
    float            emissiveFactorScale
) -> std::optional<Entity> {
    if (!part.materialTraits.hasMaterial || part.materialTraits.unlit) {
        return std::nullopt;
    }
    const float invImportScale = 1.0f / emissiveFactorScale;
    const auto& raw            = part.materialTraits.emissiveFactor;
    const float ef[3] {raw.x * invImportScale, raw.y * invImportScale, raw.z * invImportScale};
    const float lum = ef[0] * 0.2126f + ef[1] * 0.7152f + ef[2] * 0.0722f;
    if (lum <= 0.01f) {
        return std::nullopt;
    }

    const FVec3 localCenter = (part.localMax + part.localMin) * 0.5f;
    const float partExtent  =
        (part.localMax[0] - part.localMin[0]) + (part.localMax[1] - part.localMin[1]) + (part.localMax[2] - part.localMin[2]);

    const Entity glowEnt = entities.CreateEntity();
    entities.Attach(glowEnt, Components::TransformComponent {.position = localCenter});
    entities.Attach(glowEnt, Components::HierarchyComponent {.parent = parentEntity});
    entities.Attach(glowEnt, Components::NameComponent {.name = String64("Glow_" + std::string(part.name.c_str()))});
    entities.Attach(
        glowEnt, Components::LightComponent {
                     .type      = LightType::Point,
                     .color     = {ef[0], ef[1], ef[2]},
                     .intensity = lum * 35.0f,
                     .radius    = std::max(partExtent * scaleMult * 0.15f, 0.05f),
                     .direction = {0.0f, -1.0f, 0.0f},
                     .range     = std::max(partExtent * scaleMult * 2.5f, 3.0f),
                     .points    = {},
                     .twoSided  = 0,
                 }
    );
    return glowEnt;
}

} // namespace

auto InstantiatePrefab(
    IGraphicsDevice& graphics,
    IEntities&       entities,
    ISimulation&     simulation,
    PrefabID         prefabId,
    const ModelPrefab&    prefab,
    const SpawnParams&    params,
    std::vector<std::pair<Entity, PrefabPartID>>* outPartBindings
) -> std::vector<Entity> {
    const size_t perPart = params.emissiveVirtualLights ? 2u : 1u;
    std::vector<Entity> spawned;
    spawned.reserve(1u + (prefab.parts.size() * perPart) + prefab.lights.size());

    Entity rootEntity {};
    if (!params.HasPhysics()) {
        rootEntity = SpawnPrefabRoot(entities, prefab.virtualPath.c_str(), params);
        entities.Attach(
            rootEntity, PrefabInstanceComponent {
                            .prefabKey      = prefabId,
                            .animationCount = static_cast<uint32_t>(prefab.animations.size()),
                            .skeletonCount  = static_cast<uint32_t>(prefab.skeletons.size()),
                            .animated       = params.isAnimated,
                        }
        );
        spawned.push_back(rootEntity);
    }

    const Mat4x4 baseTransform = SpawnMatrix(params);
    const auto   preparedParts = PreparePrefabParts(prefab, baseTransform, params.HasPhysics(), params.useBoxColliders);

    const float scaleMult = std::max({params.scale.x, params.scale.y, params.scale.z});
    std::unordered_map<int32_t, uint32_t>   allocatedSkeletons;
    std::unordered_map<std::string, Entity> instantiatedParts;
    // Each attached SkeletalMeshComponent retains its own joint-palette ref via
    // Phase 2 ECS ownership hooks; release the stamper's temporary initial refs.
    defer releaseAllocatedSkeletons([&]() noexcept {
        for (const auto& [skeletonIndex, offset]: allocatedSkeletons) {
            if (skeletonIndex >= 0 && static_cast<size_t>(skeletonIndex) < prefab.skeletons.size()) {
                graphics.FreeJoints(offset, static_cast<uint32_t>(prefab.skeletons[skeletonIndex].joints.size()));
            }
        }
    });

    for (size_t i = 0; i < prefab.parts.size(); ++i) {
        const Entity meshEnt =
            InstantiateMeshPart(graphics, entities, simulation, prefab, prefab.parts[i], preparedParts[i], params, rootEntity, allocatedSkeletons);
        if (meshEnt == Entity {}) continue;
        instantiatedParts[prefab.parts[i].name.c_str()] = meshEnt;
        if (outPartBindings != nullptr && prefab.parts[i].meshKey.IsValid()) {
            outPartBindings->emplace_back(meshEnt, prefab.parts[i].meshKey);
        }
        spawned.push_back(meshEnt);

        if (params.emissiveVirtualLights) {
            if (const auto glowEnt = SpawnEmissiveVPL(entities, prefab.parts[i], meshEnt, scaleMult, prefab.emissiveFactorScale)) {
                spawned.push_back(*glowEnt);
            }
        }
    }

    for (const auto& part: prefab.parts) {
        if (part.csgModifiers.empty()) continue;
        const auto it = instantiatedParts.find(part.name.c_str());
        if (it == instantiatedParts.end()) continue;
        const Entity targetEntity = it->second;
        for (const auto& mod: part.csgModifiers) {
            const auto opIt = instantiatedParts.find(mod.operand_name);
            if (opIt == instantiatedParts.end()) continue;
            entities.Attach(opIt->second, Components::CSGCutterComponent {.target = targetEntity, .operation = mod.operation});
            entities.Patch<Components::MeshComponent>(opIt->second, [](auto& cutMesh) { cutMesh.flags |= DrawFlags::Hidden; });
        }
    }

    for (const auto& light: prefab.lights) {
        Mat4x4  nodeModelMat = Mat4x4::Identity();
        int32_t curr         = light.nodeIndex;
        int     guard        = 0;
        while (curr >= 0 && curr < static_cast<int32_t>(prefab.nodes.size()) && guard++ < 256) {
            nodeModelMat = prefab.nodes[curr].localTransform * nodeModelMat;
            curr         = prefab.nodes[curr].parentIndex;
        }

        const Mat4x4 worldMat = baseTransform * nodeModelMat;
        const auto   worldTRS = DecomposeTransform(worldMat);
        const auto   localTRS = DecomposeTransform(nodeModelMat);
        const Mat4x4 rotation = ComposeTransform({}, worldTRS.rotation, {1.0f, 1.0f, 1.0f});
        const FVec3  worldDir = TransformVector(rotation, {0.0f, 0.0f, -1.0f}).Normalized();

        const Entity lightEnt = entities.CreateEntity();
        entities.Attach(lightEnt, Components::NameComponent {.name = light.name});
        if (rootEntity != Entity {}) {
            entities.Attach(lightEnt, Components::TransformComponent {.position = localTRS.translation, .rotation = localTRS.rotation, .scale = localTRS.scale});
            entities.Attach(lightEnt, Components::HierarchyComponent {.parent = rootEntity});
        } else {
            entities.Attach(lightEnt, Components::TransformComponent {.position = worldTRS.translation, .rotation = worldTRS.rotation, .scale = worldTRS.scale});
        }
        entities.Attach(lightEnt, Components::WorldTransformComponent {.world = worldMat, .previous = worldMat});
        entities.Attach(
            lightEnt, Components::LightComponent {
                          .type             = light.type,
                          .color            = light.color,
                          .intensity        = light.intensity,
                          .radius           = (light.type == LightType::Spot) ? light.outerConeAngle : 0.0f,
                          .direction        = worldDir,
                          .range            = (light.range > 0.0f) ? light.range * scaleMult : 1000.0f,
                          .innerConeRadians = light.innerConeAngle,
                          .outerConeRadians = light.outerConeAngle,
                      }
        );
        entities.Attach(lightEnt, Components::SceneLightTagComponent {});
        spawned.push_back(lightEnt);
    }

    return spawned;
}

} // namespace ZHLN::Assets
