// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <Zahlen/COM/Types.hpp>
#include <Zahlen/Core/EnumFlags.hpp>
#include <Zahlen/Core/String.hpp>
#include <Zahlen/ECS/Entity.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include <Zahlen/Math/Quat.hpp>
#include <Zahlen/Physics/PhysicsIDs.hpp>
#include <Zahlen/Physics/PhysicsValues.hpp>
#include <Zahlen/Render/EnvironmentImage.hpp>
#include <Zahlen/Render/SkeletalAnimation.hpp>
#include <Zahlen/Render/Types.hpp>

namespace ZHLN::COM {
// Phase 2 COM naming: *Info for chain and nested descriptor values;
// *View for borrowed callback payloads. AssetSlice is an offset/count helper.
struct CollisionMeshInfo {
    CollisionAssetID id {};
    Span<const FVec3> vertices {};
    Span<const uint32_t> indices {};
};
struct EnvironmentImageCacheInfo {
    StringView key {};
    Extent2D extent {};
    Span<const float> rgba {};
    Span<const float> lightingRgba {};
    Option<EnvironmentSun> sun {};
    uint64_t contentHash = 0;
};
// All variable-length prefab data lives in flat caller spans. Slice offsets
// refer to the corresponding span in PrefabRegistrationInfo, not to byte offsets.
// Registration validates all references before copying/committing the prefab.
struct AssetSlice { uint32_t first = 0; uint32_t count = 0; };
struct PrefabNodeInfo {
    String64 name;
    int32_t parentIndex = -1;
    Mat4x4 localTransform = Mat4x4::Identity();
    bool hasMesh = false;
};
// Union of prefab part-local AABBs, matching native kinematic-root policy.
struct PrefabBoundsInfo {
    FVec3 min {};
    FVec3 max {};
    bool  hasParts = false;
};

struct PrefabPartInfo {
    String64 name;
    AssetID meshAsset {};
    MaterialID materialAsset {};
    MeshID mesh {};
    MaterialID defaultMaterial {};
    Mat4x4 localTransform = Mat4x4::Identity();
    uint32_t jointOffset = 0;
    bool isSkinned = false;
    int32_t nodeIndex = -1;
    int32_t skeletonIndex = -1;
    uint32_t morphOffset = 0;
    uint32_t activeMorphCount = 0;
    FVec4 defaultMorphWeights {};
    float boundingRadius = 1.0f;
    FVec3 localMin {};
    FVec3 localMax {};
    CollisionAssetID collision {};
    bool hasBoxCollider = false;
    FVec3 boxHalfExtents {0.5f, 0.5f, 0.5f};
    FVec3 boxCenter {};
    // Some importers intentionally use the same simplified box for both the
    // static/mesh and dynamic/box collider choices. Preserve that shape kind
    // without a native Physics collider variant or a triangulated-box
    // approximation.
    bool useBoxForMeshCollider = false;
    // Optional second mesh child, e.g. BSP invisible-but-solid tool faces.
    // Combined with the selected mesh/box fallback as an engine-owned compound;
    // does not enlarge or replace the independent box-collider choice.
    CollisionAssetID additionalMeshCollision {};
    DrawFlags drawFlags = DrawFlags::None;
    AssetSlice csgModifiers {};
};
struct PrefabJointInfo {
    String64 name;
    int32_t parentIndex = -1;
    int32_t nodeIndex = -1;
    Mat4x4 inverseBindMatrix = Mat4x4::Identity();
};
struct PrefabSkeletonInfo { String64 name; AssetSlice joints {}; };
struct PrefabChannelInfo {
    int32_t targetNodeIndex = -1;
    AnimationPathType path = AnimationPathType::Translation;
    InterpolationType interpolation = InterpolationType::Linear;
    AssetSlice keyTimes {};
    // Cubic TRS channels carry tangent/value/tangent triples. Weight channels
    // retain the importer's compact value-only playback representation.
    AssetSlice keyValues {};
};
struct PrefabAnimationInfo { String64 name; float duration = 0.0f; AssetSlice channels {}; };
struct PrefabLightInfo {
    String64 name;
    int32_t nodeIndex = -1;
    LightType type = LightType::Point;
    FVec3 color {1.0f, 1.0f, 1.0f};
    float intensity = 1.0f;
    float range = 0.0f;
    float innerConeAngle = 0.0f;
    float outerConeAngle = 0.78539816339f;
};
struct PrefabCSGModifierInfo { CSGOperation operation {}; String64 operandName; };
struct PrefabRegistrationInfo {
    StringView virtualPath {};
    float emissiveFactorScale = 100.0f;
    uint32_t maxTextureDimension = 1024;
    Span<const PrefabNodeInfo> nodes {};
    Span<const PrefabPartInfo> parts {};
    Span<const PrefabSkeletonInfo> skeletons {};
    Span<const PrefabJointInfo> joints {};
    Span<const PrefabAnimationInfo> animations {};
    Span<const PrefabChannelInfo> channels {};
    Span<const float> keyTimes {};
    Span<const float> keyValues {};
    Span<const PrefabLightInfo> lights {};
    Span<const PrefabCSGModifierInfo> csgModifiers {};
};
// GPU-only replacement, never a replacement of CPU prefab/animation storage.
// One entry per cached part, in the original order. Mesh ownership transfers
// only on success; caller owns everything on failure. Call between frames.
struct PrefabPartGPUInfo {
    AssetID meshAsset {};
    MaterialID materialAsset {};
    MeshID mesh {};
    MaterialID material {};
    uint32_t morphOffset = 0;
    uint32_t activeMorphCount = 0;
};
struct PrefabGPUReplacementInfo {
    uint64_t hash = 0;
    uint64_t deviceGeneration = 0;
    uint64_t expectedRevision = 0;
    Span<const PrefabPartGPUInfo> parts {};
};
struct PrefabPartBoundsInfo {
    int32_t nodeIndex      = -1;
    bool    isSkinned      = false;
    Mat4x4  localTransform = Mat4x4::Identity();
    FVec3   localMin       {};
    FVec3   localMax       {};
};

// Paired entity + role-typed physics body handle returned by
// IAssetLibrary::SpawnStatic / SpawnDynamic / SpawnKinematic.
template <typename BodyIDType>
struct Spawned {
    Entity     entity {};
    BodyIDType body   {};

    [[nodiscard]] constexpr explicit operator bool() const noexcept {
        return entity.IsValid() && body.IsValid();
    }
    constexpr auto operator<=>(const Spawned&) const noexcept = default;
};

// Opt-in spawn flags for IAssetLibrary::Instantiate* (None = 0 is the no-op
// default when no PrefabSpawnFlags slice is passed; InstantiateDynamic* always
// enables box colliders regardless of flags).
enum class PrefabSpawnFlags : uint32_t {
    None                  = 0,
    Animate               = 1u << 0,
    EmissiveVirtualLights = 1u << 1,
    BoxColliders          = 1u << 2,
};

// Orthogonal visual material-property overrides passed through COM::InChain to
// IAssetLibrary::Instantiate* and IAssetLibrary::Spawn* (alongside
// Physics::Pose, DrawFlags, PrefabSpawnFlags, ZHLN::MaterialID,
// ZHLN::COM::MaterialConfig, and role-legal Physics modifiers).
// Each slice is one mandatory value; the presence of the slice in the spawn
// chain is the override. A chain without the slice leaves the prefab or
// procedural default untouched.
struct ColorOverride {
    FVec4 color {};
};
struct RoughnessOverride {
    float roughness = 0.5f;
};
struct MetallicOverride {
    float metallic = 0.0f;
};

template <typename T> inline constexpr bool AssetWireValue = std::is_standard_layout_v<T> && std::is_trivially_copyable_v<T>;
static_assert(AssetWireValue<PrefabBoundsInfo> && AssetWireValue<PrefabPartBoundsInfo>);
static_assert(AssetWireValue<PrefabCSGModifierInfo>);
static_assert(AssetWireValue<PrefabPartGPUInfo> && AssetWireValue<PrefabGPUReplacementInfo>);
static_assert(AssetWireValue<CollisionMeshInfo> && AssetWireValue<EnvironmentImageCacheInfo>);
static_assert(AssetWireValue<AssetSlice> && AssetWireValue<PrefabNodeInfo> && AssetWireValue<PrefabPartInfo>);
static_assert(AssetWireValue<PrefabJointInfo> && AssetWireValue<PrefabSkeletonInfo> && AssetWireValue<PrefabChannelInfo>);
static_assert(AssetWireValue<PrefabAnimationInfo> && AssetWireValue<PrefabLightInfo> && AssetWireValue<PrefabRegistrationInfo>);
static_assert(AssetWireValue<ColorOverride> && AssetWireValue<RoughnessOverride> && AssetWireValue<MetallicOverride>);
static_assert(AssetWireValue<Spawned<Physics::StaticBodyID>> &&
              AssetWireValue<Spawned<Physics::KinematicBodyID>> &&
              AssetWireValue<Spawned<Physics::DynamicBodyID>>);
static_assert(sizeof(ColorOverride) == 16);
} // namespace ZHLN::COM

namespace ZHLN {
template <>
inline constexpr bool EnableEnumFlags<COM::PrefabSpawnFlags> = true;
} // namespace ZHLN
