// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <Zahlen/COM/Types.hpp>
#include <Zahlen/Render/IDs.hpp>
#include <Zahlen/Physics/IDs.hpp>
#include <Zahlen/Core/EnumFlags.hpp>
#include <Zahlen/Core/Hash.hpp>
#include <Zahlen/Core/ResourceID.hpp>
#include <Zahlen/Core/String.hpp>
#include <Zahlen/ECS/Entity.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include <Zahlen/Math/Quat.hpp>
#include <Zahlen/Physics/IDs.hpp>
#include <Zahlen/Physics/Values.hpp>
#include <Zahlen/Render/EnvironmentImage.hpp>
#include <Zahlen/Render/SkeletalAnimation.hpp>
#include <Zahlen/Render/Types.hpp>

namespace ZHLN {
namespace Assets {
class AssetManager;
} // namespace Assets

struct PrefabTag {
  private:
    friend class Assets::AssetManager;
    template <typename T>
    [[nodiscard]] static constexpr auto Raw(T id) noexcept -> uint64_t {
        return id._raw;
    }
};
using PrefabID = ResourceID<PrefabTag, 0>;
static_assert(sizeof(PrefabID) == 8 && std::is_standard_layout_v<PrefabID> && std::is_trivially_copyable_v<PrefabID>);

struct PrefabPartTag {};
using PrefabPartID = ResourceID<PrefabPartTag, 0>;
static_assert(sizeof(PrefabPartID) == 8 && std::is_standard_layout_v<PrefabPartID> && std::is_trivially_copyable_v<PrefabPartID>);

struct CachedMeshTag {};
using CachedMeshID = ResourceID<CachedMeshTag, 0>;
static_assert(sizeof(CachedMeshID) == 8 && std::is_standard_layout_v<CachedMeshID> && std::is_trivially_copyable_v<CachedMeshID>);

// Identifies the cached prefab instantiated on a root entity. Lives in the
// Assets COM vocabulary rather than Core Engine/Components.hpp so plugins and
// extensions (e.g. Animation::Layer) share it directly through IEntities.
struct PrefabInstanceComponent {
    PrefabID prefabKey {};
    uint32_t animationCount = 0;
    uint32_t skeletonCount  = 0;
    bool     animated       = false;
};
static_assert(std::is_standard_layout_v<PrefabInstanceComponent> && std::is_trivially_copyable_v<PrefabInstanceComponent>);

// Phase 2 COM naming: *Info for chain and nested descriptor values;
// *View for borrowed callback payloads. AssetSlice is an offset/count helper.
struct EnvironmentImageCacheInfo {
    COM::StringView key {};
    Extent2D extent {};
    COM::Span<const float> rgba {};
    COM::Span<const float> lightingRgba {};
    COM::Option<EnvironmentSun> sun {};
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
    String64     name;
    PrefabPartID meshKey {};
    // Registered MaterialID created on IGraphicsDevice (e.g. via CreateMaterial).
    // Ownership transfers to the cache on successful RegisterPrefab; empty is
    // permitted for placeholder parts without a GPU material.
    MaterialID materialAsset {};
    // The buffers the importer uploaded. There is no mesh handle in this
    // boundary any more: whoever decoded the geometry owns the result.
    ZHLN::MeshBuffers mesh {};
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
    Physics::CollisionShapeID collision {};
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
    Physics::CollisionShapeID additionalMeshCollision {};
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
    COM::StringView virtualPath {};
    float emissiveFactorScale = 100.0f;
    uint32_t maxTextureDimension = 1024;
    COM::Span<const PrefabNodeInfo> nodes {};
    COM::Span<const PrefabPartInfo> parts {};
    COM::Span<const PrefabSkeletonInfo> skeletons {};
    COM::Span<const PrefabJointInfo> joints {};
    COM::Span<const PrefabAnimationInfo> animations {};
    COM::Span<const PrefabChannelInfo> channels {};
    COM::Span<const float> keyTimes {};
    COM::Span<const float> keyValues {};
    COM::Span<const PrefabLightInfo> lights {};
    COM::Span<const PrefabCSGModifierInfo> csgModifiers {};
};
// GPU-only replacement, never a replacement of CPU prefab/animation storage.
// One entry per cached part, in the original order. Mesh and material ownership
// transfers only on success; caller owns everything on failure. Live
// MeshComponent::buffers and MeshComponent::materialAsset (when not overridden)
// are rebound directly to the replacement handles. Call between frames.
struct PrefabPartGPUInfo {
    PrefabPartID meshKey {};
    // The buffers the importer uploaded. There is no mesh handle in this
    // boundary any more: whoever decoded the geometry owns the result.
    ZHLN::MeshBuffers mesh {};
    MaterialID material {};
    uint32_t morphOffset = 0;
    uint32_t activeMorphCount = 0;
};
struct PrefabGPUReplacementInfo {
    PrefabID id {};
    uint64_t expectedRevision = 0;
    COM::Span<const PrefabPartGPUInfo> parts {};
};
struct PrefabPartBoundsInfo {
    int32_t nodeIndex      = -1;
    bool    isSkinned      = false;
    Mat4x4  localTransform = Mat4x4::Identity();
    FVec3   localMin       {};
    FVec3   localMax       {};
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

template <typename T> inline constexpr bool AssetWireValue = std::is_standard_layout_v<T> && std::is_trivially_copyable_v<T>;
static_assert(AssetWireValue<PrefabBoundsInfo> && AssetWireValue<PrefabPartBoundsInfo>);
static_assert(AssetWireValue<PrefabCSGModifierInfo>);
static_assert(AssetWireValue<PrefabPartGPUInfo> && AssetWireValue<PrefabGPUReplacementInfo>);
static_assert(AssetWireValue<EnvironmentImageCacheInfo>);
static_assert(AssetWireValue<AssetSlice> && AssetWireValue<PrefabNodeInfo> && AssetWireValue<PrefabPartInfo>);
static_assert(AssetWireValue<PrefabJointInfo> && AssetWireValue<PrefabSkeletonInfo> && AssetWireValue<PrefabChannelInfo>);
static_assert(AssetWireValue<PrefabAnimationInfo> && AssetWireValue<PrefabLightInfo> && AssetWireValue<PrefabRegistrationInfo>);
} // namespace ZHLN

namespace ZHLN {
template <>
inline constexpr bool EnableEnumFlags<PrefabSpawnFlags> = true;
} // namespace ZHLN
