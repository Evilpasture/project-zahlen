// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <CommandLine/CommandLine.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/Core/Description.hpp>
#include <Zahlen/ECS/Entity.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include <Zahlen/Math/Transform.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/Render/RenderComponents.hpp>
#include <Zahlen/Render/SkeletalAnimation.hpp>
#include <Zahlen/Render/Types.hpp>
#include <glTF/GLTFDocument.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string_view>
#include <vector>

namespace ZHLN::Samples {

// Mirrors ZHLN::PoseInterpolationMode (defined in the ZHLN.ProceduralAnimation
// module) without importing a C++20 module from a plain header.
enum class RigPoseInterpolation : uint8_t {
    Bicubic,
    SpringDamper,
};

// Shared environment tuning for procedural-rig samples. Populated via
// ZHLN::CLI::LoadEnv so ZHLN_* environment variables seed defaults without exposing
// internal rig knobs as CLI flags.
struct ProceduralRigConfig {
    std::filesystem::path rig ZHLN_ANNOTATION(CLI::Env<"ZHLN_PROCEDURAL_RIG"> {});
    RigPoseInterpolation  poseInterpolation ZHLN_ANNOTATION(CLI::Env<"ZHLN_POSE_INTERPOLATION"> {}, = CLI::KebabEnum {}) =
        RigPoseInterpolation::SpringDamper;
    float springStiffness         ZHLN_ANNOTATION(CLI::Env<"ZHLN_SPRING_STIFFNESS"> {})            = 2500.0f;
    float springDampingFactor     ZHLN_ANNOTATION(CLI::Env<"ZHLN_SPRING_DAMPING_FACTOR"> {})       = 0.90f;
    float bicubicTension          ZHLN_ANNOTATION(CLI::Env<"ZHLN_BICUBIC_TENSION"> {})             = 0.0f;
    float legIKWeight             ZHLN_ANNOTATION(CLI::Env<"ZHLN_LEG_IK_WEIGHT"> {})               = 0.65f;
    float pelvisDropWeight        ZHLN_ANNOTATION(CLI::Env<"ZHLN_PELVIS_DROP_WEIGHT"> {})          = 1.0f;
    float maxFootHeightCorrection ZHLN_ANNOTATION(CLI::Env<"ZHLN_MAX_FOOT_HEIGHT_CORRECTION"> {})  = 0.18f;
    float maxLegExtension         ZHLN_ANNOTATION(CLI::Env<"ZHLN_MAX_LEG_EXTENSION"> {})           = 0.98f;
    float maxIKBodyTiltDegrees    ZHLN_ANNOTATION(CLI::Env<"ZHLN_MAX_IK_BODY_TILT_DEGREES"> {})    = 10.0f;
    float maxAnkleSidewaysDegrees ZHLN_ANNOTATION(CLI::Env<"ZHLN_MAX_ANKLE_SIDEWAYS_DEGREES"> {})  = 15.0f;
    float maxAnkleForwardDegrees  ZHLN_ANNOTATION(CLI::Env<"ZHLN_MAX_ANKLE_FORWARD_DEGREES"> {})   = 35.0f;
    bool  enableGait              ZHLN_ANNOTATION(CLI::Env<"ZHLN_DISABLE_GAIT"> {}, = CLI::Negated {})              = true;
    bool  enableGravityBounce     ZHLN_ANNOTATION(CLI::Env<"ZHLN_DISABLE_GRAVITY_BOUNCE"> {}, = CLI::Negated {})    = true;
    bool  enableLegIK             ZHLN_ANNOTATION(CLI::Env<"ZHLN_DISABLE_IK"> {}, = CLI::Negated {})                = true;
    bool  worldLockFeet           ZHLN_ANNOTATION(CLI::Env<"ZHLN_WORLD_LOCK_FEET"> {})                               = false;
    bool  enableAccelerationTilt  ZHLN_ANNOTATION(CLI::Env<"ZHLN_DISABLE_ACCELERATION_TILT"> {}, = CLI::Negated {}) = true;
    bool  enableUpperBody         ZHLN_ANNOTATION(CLI::Env<"ZHLN_DISABLE_UPPER_BODY"> {}, = CLI::Negated {})        = true;
    bool  enableSecondaryMotion   ZHLN_ANNOTATION(CLI::Env<"ZHLN_DISABLE_SECONDARY_MOTION"> {}, = CLI::Negated {})  = true;
    bool  authoredPoseOnly        ZHLN_ANNOTATION(CLI::Env<"ZHLN_KEYFRAME_ONLY"> {}, = CLI::Env<"ZHLN_AUTHORED_POSE_ONLY"> {}) = false;
};

struct HiddenHeadMesh {
    Entity    entity {};
    DrawFlags originalFlags = DrawFlags::None;
};

// Case- and separator-insensitive canonicalization matching the procedural
// rig mapper ('DEF-Head', 'def_head', and 'DEFHead' all normalize to 'defhead').
[[nodiscard]] inline auto CanonicalNodeName(std::string_view name) -> std::array<char, 96> {
    std::array<char, 96> result {};
    size_t               write = 0;
    for (char c: name) {
        if (write + 1 >= result.size()) {
            break;
        }
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
            result[write++] = c;
        }
    }
    return result;
}

[[nodiscard]] inline auto IsHeadVisualName(std::string_view name) -> bool {
    const auto             canonical = CanonicalNodeName(name);
    const std::string_view value(canonical.data());
    return value == "head" || value == "defhead" || value == "orghead" || value.find("head") != std::string_view::npos ||
           value.find("face") != std::string_view::npos || value.find("visor") != std::string_view::npos ||
           value.find("eye") != std::string_view::npos || value.find("hair") != std::string_view::npos ||
           value.find("ponytail") != std::string_view::npos || value.find("braid") != std::string_view::npos ||
           value.find("hat") != std::string_view::npos || value.find("beanie") != std::string_view::npos ||
           value.find("helmet") != std::string_view::npos || value == "cap" ||
           value.find("glasses") != std::string_view::npos || value.find("goggles") != std::string_view::npos;
}

[[nodiscard]] inline auto IsNodeUnder(const GLTF::Document& prefab, int32_t node, int32_t ancestor) -> bool {
    for (size_t depth = 0; depth < prefab.nodes.size() && node >= 0 && node < static_cast<int32_t>(prefab.nodes.size()); ++depth) {
        if (node == ancestor) {
            return true;
        }
        node = prefab.nodes[static_cast<size_t>(node)].parentIndex;
    }
    return false;
}

[[nodiscard]] inline auto GetPrefabNodeModelTransform(const GLTF::Document& prefab, int32_t node) -> Mat4x4 {
    if (node < 0 || node >= static_cast<int32_t>(prefab.nodes.size())) {
        return Mat4x4::Identity();
    }
    Mat4x4  transform = prefab.nodes[static_cast<size_t>(node)].localTransform;
    int32_t parent    = prefab.nodes[static_cast<size_t>(node)].parentIndex;
    for (size_t depth = 0; depth < prefab.nodes.size() && parent >= 0 && parent < static_cast<int32_t>(prefab.nodes.size()); ++depth) {
        transform = prefab.nodes[static_cast<size_t>(parent)].localTransform * transform;
        parent    = prefab.nodes[static_cast<size_t>(parent)].parentIndex;
    }
    return transform;
}

[[nodiscard]] inline auto HasHeadVisualAncestor(const GLTF::Document& prefab, int32_t node) -> bool {
    for (size_t depth = 0; depth < prefab.nodes.size() && node >= 0 && node < static_cast<int32_t>(prefab.nodes.size()); ++depth) {
        if (IsHeadVisualName(std::string_view(prefab.nodes[static_cast<size_t>(node)].name))) {
            return true;
        }
        node = prefab.nodes[static_cast<size_t>(node)].parentIndex;
    }
    return false;
}

[[nodiscard]] inline auto IsHeadDominatedSkin(const GLTF::Document& prefab, int32_t skeletonIndex) -> bool {
    if (skeletonIndex < 0 || skeletonIndex >= static_cast<int32_t>(prefab.skeletons.size())) {
        return false;
    }
    const auto& joints = prefab.skeletons[static_cast<size_t>(skeletonIndex)].joints;
    if (joints.empty()) {
        return false;
    }
    size_t headJoints  = 0;
    size_t bodyAnchors = 0;
    for (const Joint& joint: joints) {
        headJoints += IsHeadVisualName(std::string_view(joint.name)) ? 1u : 0u;
        const auto             canonical = CanonicalNodeName(std::string_view(joint.name));
        const std::string_view name(canonical.data());
        bodyAnchors += (name.find("hips") != std::string_view::npos || name.find("chest") != std::string_view::npos ||
                        name.find("thigh") != std::string_view::npos || name.find("shin") != std::string_view::npos ||
                        name.find("foot") != std::string_view::npos || name.find("upperarm") != std::string_view::npos ||
                        name.find("forearm") != std::string_view::npos) ?
                           1u :
                           0u;
    }
    return headJoints > 0 && bodyAnchors == 0;
}

[[nodiscard]] inline auto IsCompactHeadAccessory(
    const GLTF::Document& prefab, int32_t nodeIndex, FVec3 headPosition, FVec3 neckPosition, float headScale
) -> bool {
    for (const auto& part: prefab.parts) {
        if (part.nodeIndex != nodeIndex || part.primitive >= prefab.primitives.size()) {
            continue;
        }
        const auto&  prim       = prefab.primitives[part.primitive];
        const Mat4x4 model      = GetPrefabNodeModelTransform(prefab, part.nodeIndex);
        const FVec3  halfExtent = (prim.localMax - prim.localMin) * 0.5f;
        const FVec3  center     = TransformPoint(model, (prim.localMin + prim.localMax) * 0.5f);
        const float  radius     = TransformVector(model, halfExtent).Length();
        if (radius > headScale * 3.5f) {
            continue;
        }
        const FVec3 delta          = center - headPosition;
        const float planarDistance = std::sqrt((delta.x * delta.x) + (delta.z * delta.z));
        if (planarDistance <= headScale * 1.8f && delta.y >= (neckPosition.y - headPosition.y) - headScale * 0.25f &&
            delta.y <= headScale * 2.5f) {
            return true;
        }
    }
    return false;
}

[[nodiscard]] inline auto IsHeadRestingPart(
    const GLTF::Document& prefab, int32_t nodeIndex, FVec3 headPosition, FVec3 neckPosition, float headScale
) -> bool {
    for (const auto& part: prefab.parts) {
        if (part.nodeIndex != nodeIndex || part.primitive >= prefab.primitives.size()) {
            continue;
        }
        const auto&  prim       = prefab.primitives[part.primitive];
        const Mat4x4 model      = GetPrefabNodeModelTransform(prefab, part.nodeIndex);
        const FVec3  halfExtent = (prim.localMax - prim.localMin) * 0.5f;
        const FVec3  center     = TransformPoint(model, (prim.localMin + prim.localMax) * 0.5f);
        const FVec3  extent     = (model.Column(0).XYZ() * halfExtent.x).Abs() + (model.Column(1).XYZ() * halfExtent.y).Abs() +
                                  (model.Column(2).XYZ() * halfExtent.z).Abs();
        if (center.y - extent.y < neckPosition.y - headScale * 0.35f) {
            continue;
        }
        const float reach = headScale * 1.8f;
        if (std::abs(center.x - headPosition.x) > reach + extent.x || std::abs(center.z - headPosition.z) > reach + extent.z) {
            continue;
        }
        return true;
    }
    return false;
}

// Collects visual parts that first-person view should hide alongside the
// procedural palette mask (head-parented nodes, head-only skins, compact worn
// accessories, and parts modelled above the neck line such as hats/hair shells).
inline void CollectFirstPersonHeadMeshes(
    IEntities&                 entities,
    const GLTF::Document&      prefab,
    std::span<const Entity>    visualParts,
    std::vector<HiddenHeadMesh>& headMeshes
) {
    int32_t headNode = -1;
    int32_t neckNode = -1;
    for (size_t node = 0; node < prefab.nodes.size(); ++node) {
        const auto             canonical = CanonicalNodeName(std::string_view(prefab.nodes[node].name));
        const std::string_view name(canonical.data());
        if (headNode < 0 && (name == "head" || name == "defhead" || name == "orghead")) {
            headNode = static_cast<int32_t>(node);
        }
        if (neckNode < 0 && (name == "neck" || name == "defneck" || name == "orgneck")) {
            neckNode = static_cast<int32_t>(node);
        }
    }
    const FVec3 headPosition = GetPrefabNodeModelTransform(prefab, headNode).Column(3).XYZ();
    const FVec3 neckPosition = GetPrefabNodeModelTransform(prefab, neckNode).Column(3).XYZ();
    const float headScale    = headNode >= 0 && neckNode >= 0 ? std::max((headPosition - neckPosition).Length(), 0.06f) : 0.12f;

    headMeshes.clear();
    for (const Entity entity: visualParts) {
        const auto mesh = entities.Get<Components::MeshComponent>(entity);
        if (!mesh || mesh->nodeIndex < 0 || mesh->nodeIndex >= static_cast<int32_t>(prefab.nodes.size())) {
            continue;
        }
        const bool underHead     = headNode >= 0 && IsNodeUnder(prefab, mesh->nodeIndex, headNode);
        const auto skeletalMesh  = entities.Get<Components::SkeletalMeshComponent>(entity);
        const bool headSkin      = skeletalMesh && IsHeadDominatedSkin(prefab, skeletalMesh->skeletonIndex);
        const bool headAccessory = headNode >= 0 && (IsCompactHeadAccessory(prefab, mesh->nodeIndex, headPosition, neckPosition, headScale) ||
                                                     IsHeadRestingPart(prefab, mesh->nodeIndex, headPosition, neckPosition, headScale));
        if (underHead || HasHeadVisualAncestor(prefab, mesh->nodeIndex) || headSkin || headAccessory) {
            headMeshes.push_back({.entity = entity, .originalFlags = mesh->flags});
        }
    }
}

inline void SetHeadMeshesHidden(IEntities& entities, std::span<const HiddenHeadMesh> headMeshes, bool hidden) {
    for (const HiddenHeadMesh& headMesh: headMeshes) {
        entities.Patch<Components::MeshComponent>(headMesh.entity, [&](auto& mesh) {
            mesh.flags = hidden ? (headMesh.originalFlags | DrawFlags::Hidden) : headMesh.originalFlags;
        });
    }
}

} // namespace ZHLN::Samples
