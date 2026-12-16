// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "AssetLibrary.hpp"
#include "AssetManager.hpp"
#include "ModelPrefab.hpp"
#include "PrefabFactory.hpp"
#include "PrefabSpawnParams.hpp"

#include <Zahlen/Core/Hash.hpp>
#include <Zahlen/COM/AssetTypes.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/IEntityLifecycle.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/COM/IServiceRegistry.hpp>
#include <Zahlen/COM/ISimulation.hpp>
#include <Zahlen/Core/COM/ArrayView.hpp>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <expected>
#include <limits>
#include <memory>
#include <new>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace ZHLN::Assets {

namespace {

using namespace ZHLN::COM;

template <typename T>
[[nodiscard]] bool Valid(Span<T> value) noexcept {
    return value.size == 0 || value.data != nullptr;
}

[[nodiscard]] bool Valid(StringView value) noexcept {
    return value.size == 0 || value.data != nullptr;
}

[[nodiscard]] auto Text(StringView value) noexcept -> std::string_view {
    return value.size != 0 ? std::string_view(value.data, value.size) : std::string_view {};
}

template <typename T>
[[nodiscard]] auto ReadNode(const ChainInNode* chain) noexcept -> Result<T> {
    if (chain == nullptr) return Error::NullArgument;
    std::optional<T>   value;
    const Result<void> res = DispatchInChain<T>(chain, [&](const T& node) noexcept -> Result<void> {
        value = node;
        return Success;
    });
    if (!res.HasValue()) return res.Error();
    if (!value.has_value()) return Error::InvalidArgument;
    return *value;
}

[[nodiscard]] auto InspectTraits(const IGraphicsDevice& graphics, MaterialID id) noexcept -> std::optional<CachedMaterialTraits> {
    if (id == MaterialID {}) return std::nullopt;
    const auto inspected = graphics.InspectMaterial(id);
    if (!inspected) return std::nullopt;
    const MaterialConfig           cfg   = (*inspected)->Config();
    const Material::Transmission trans = (*inspected)->Transmission();
    return CachedMaterialTraits {
        .hasMaterial    = true,
        .unlit          = cfg.unlit,
        .forwardOnly    = (cfg.alphaMode == AlphaMode::Blend) || (!cfg.unlit && trans.transmissionFactor > 0.0f),
        .emissiveFactor = cfg.emissive,
    };
}

// Pure unpack of a caller's synchronous spawn chain. Physics modifier slices
// are validated and forwarded as raw ChainInNode headers pointing straight to
// the caller's payloads — no unpack/re-pack round-trip.
template <typename... AllowedSlices>
[[nodiscard]] auto UnpackSpawnParams(
    SpawnBodyRole          role,
    bool                   forceBoxColliders,
    const ChainInNode*     spawnChain,
    const IGraphicsDevice& graphics
) noexcept -> std::expected<SpawnParams, Error> {
    SpawnParams params {};
    params.bodyRole        = role;
    params.useBoxColliders = forceBoxColliders;
    if (spawnChain == nullptr) {
        return params;
    }

    bool sawSurface    = false;
    bool sawPhysicsMat = false;

    const Result<void> res = DispatchInChain<AllowedSlices...>(
        spawnChain,
        [&]<typename SliceT>(const SliceT& slice) noexcept -> Result<void> {
            using S = std::remove_cvref_t<SliceT>;
            if constexpr (std::is_same_v<S, Physics::Pose>) {
                params.position = slice.position;
                params.rotation = slice.rotation;
                params.scale    = slice.scale;
                return Success;
            } else if constexpr (std::is_same_v<S, DrawFlags>) {
                params.drawFlags = slice;
                return Success;
            } else if constexpr (std::is_same_v<S, PrefabSpawnFlags>) {
                params.isAnimated            = HasFlag(slice, PrefabSpawnFlags::Animate);
                params.emissiveVirtualLights = HasFlag(slice, PrefabSpawnFlags::EmissiveVirtualLights);
                params.useBoxColliders      |= HasFlag(slice, PrefabSpawnFlags::BoxColliders);
                return Success;
            } else if constexpr (std::is_same_v<S, MaterialID>) {
                params.materialOverrideAsset = slice;
                if (slice != MaterialID {}) {
                    if (const auto traits = InspectTraits(graphics, slice)) {
                        params.materialOverrideTraits = *traits;
                    }
                }
                return Success;
            } else {
                if constexpr (std::is_same_v<S, Physics::SurfaceMaterial>) {
                    if (sawPhysicsMat) return Error::DuplicateExtension;
                    sawSurface = true;
                } else if constexpr (std::is_same_v<S, Physics::PhysicsMaterialID>) {
                    if (sawSurface) return Error::DuplicateExtension;
                    sawPhysicsMat = true;
                } else if constexpr (std::is_same_v<S, Physics::Sensor>) {
                    params.physicsModifiers.isSensor = true;
                }
                return params.physicsModifiers.Push(slice) ? Result<void>(Success) : Result<void>(Error::InvalidArgument);
            }
        }
    );
    if (!res.HasValue()) {
        return std::unexpected(res.Error());
    }
    return params;
}

class PrefabRigCOM final: public Implements<PrefabRigCOM, IPrefabRig> {
  public:
    PrefabRigCOM(
        uint64_t                          revision,
        std::string                       virtualPath,
        std::vector<PrefabNodeInfo>       nodes,
        std::vector<PrefabPartBoundsInfo> parts,
        std::vector<PrefabSkeletonInfo>   skeletons,
        std::vector<PrefabJointInfo>      joints,
        std::vector<PrefabAnimationInfo>  animations,
        std::vector<PrefabChannelInfo>    channels,
        std::vector<float>                keyTimes,
        std::vector<float>                keyValues
    ) noexcept
        : _revision(revision)
        , _virtualPath(std::move(virtualPath))
        , _nodes(std::move(nodes))
        , _parts(std::move(parts))
        , _skeletons(std::move(skeletons))
        , _joints(std::move(joints))
        , _animations(std::move(animations))
        , _channels(std::move(channels))
        , _keyTimes(std::move(keyTimes))
        , _keyValues(std::move(keyValues)) {
    }

    [[nodiscard]] uint64_t                         Revision() const noexcept override { return _revision; }
    [[nodiscard]] StringView                       VirtualPath() const noexcept override { return {_virtualPath.data(), _virtualPath.size()}; }
    [[nodiscard]] Span<const PrefabNodeInfo>       Nodes() const noexcept override { return {_nodes.data(), _nodes.size()}; }
    [[nodiscard]] Span<const PrefabPartBoundsInfo> Parts() const noexcept override { return {_parts.data(), _parts.size()}; }
    [[nodiscard]] Span<const PrefabSkeletonInfo>   Skeletons() const noexcept override { return {_skeletons.data(), _skeletons.size()}; }
    [[nodiscard]] Span<const PrefabJointInfo>      Joints() const noexcept override { return {_joints.data(), _joints.size()}; }
    [[nodiscard]] Span<const PrefabAnimationInfo>  Animations() const noexcept override { return {_animations.data(), _animations.size()}; }
    [[nodiscard]] Span<const PrefabChannelInfo>    Channels() const noexcept override { return {_channels.data(), _channels.size()}; }
    [[nodiscard]] Span<const float>                KeyTimes() const noexcept override { return {_keyTimes.data(), _keyTimes.size()}; }
    [[nodiscard]] Span<const float>                KeyValues() const noexcept override { return {_keyValues.data(), _keyValues.size()}; }

  private:
    uint64_t                          _revision = 0;
    std::string                       _virtualPath;
    std::vector<PrefabNodeInfo>       _nodes;
    std::vector<PrefabPartBoundsInfo> _parts;
    std::vector<PrefabSkeletonInfo>   _skeletons;
    std::vector<PrefabJointInfo>      _joints;
    std::vector<PrefabAnimationInfo>  _animations;
    std::vector<PrefabChannelInfo>    _channels;
    std::vector<float>                _keyTimes;
    std::vector<float>                _keyValues;
};

class AssetLibraryCOM final: public Implements<AssetLibraryCOM, IAssetLibrary> {
  public:
    explicit AssetLibraryCOM(IEngine& engine) noexcept: _engine(&engine) {
        if (auto lifecycle = COM::Ref<IEntityLifecycle>::Adopt(engine.Query<IEntityLifecycle>())) {
            if (const auto tok = lifecycle->AddCleanupCallback(&AssetLibraryCOM::OnEntityCleanupThunk, this); tok.HasValue()) {
                _lifecycle    = lifecycle.Get();
                _cleanupToken = tok.Value();
            }
        }
    }

    ~AssetLibraryCOM() noexcept {
        if (_lifecycle != nullptr && _cleanupToken != 0) {
            _lifecycle->RemoveCleanupCallback(_cleanupToken);
            _cleanupToken = 0;
            _lifecycle    = nullptr;
        }
        ClearCache();
    }

    PrefabPartID AssetHash(StringView name) const noexcept override {
        return PrefabPartID {Hash64(Text(name))};
    }

    uint64_t PrefabHash(StringView virtualPath) const noexcept override {
        return Hash64(Text(virtualPath));
    }

    bool HasPrefab(uint64_t hash) const noexcept override {
        return _manager.BorrowCachedPrefab(hash) != nullptr;
    }

    Option<PrefabInfo> DescribePrefab(uint64_t hash) const noexcept override {
        const ModelPrefab* prefab = _manager.BorrowCachedPrefab(hash);
        if (prefab == nullptr) return std::nullopt;

        float maxRadius = 0.0f;
        for (const ModelPart& part: prefab->parts) {
            maxRadius = std::max(maxRadius, part.boundingRadius);
        }
        return PrefabInfo {
            .hash                = hash,
            .partCount           = static_cast<uint32_t>(prefab->parts.size()),
            .nodeCount           = static_cast<uint32_t>(prefab->nodes.size()),
            .skeletonCount       = static_cast<uint32_t>(prefab->skeletons.size()),
            .animationCount      = static_cast<uint32_t>(prefab->animations.size()),
            .lightCount          = static_cast<uint32_t>(prefab->lights.size()),
            .boundingRadius      = maxRadius,
            .emissiveFactorScale = prefab->emissiveFactorScale,
            .maxTextureDimension = prefab->maxTextureDimension,
            .gpuResourcesReady   = prefab->gpu.IsLive(),
            .gpuDeviceGeneration = prefab->gpu.deviceGeneration,
            .gpuRevision         = prefab->gpuRevision,
        };
    }

    Option<PrefabBoundsInfo> GetPrefabBounds(uint64_t hash) const noexcept override {
        const ModelPrefab* prefab = _manager.BorrowCachedPrefab(hash);
        if (prefab == nullptr) return std::nullopt;
        PrefabBoundsInfo bounds {};
        for (const auto& part: prefab->parts) {
            if (!bounds.hasParts) {
                bounds.min      = part.localMin;
                bounds.max      = part.localMax;
                bounds.hasParts = true;
            } else {
                bounds.min = {std::min(bounds.min.x, part.localMin.x), std::min(bounds.min.y, part.localMin.y), std::min(bounds.min.z, part.localMin.z)};
                bounds.max = {std::max(bounds.max.x, part.localMax.x), std::max(bounds.max.y, part.localMax.y), std::max(bounds.max.z, part.localMax.z)};
            }
        }
        return bounds;
    }

    Option<uint64_t> PrefabRevision(uint64_t hash) const noexcept override {
        const ModelPrefab* prefab = _manager.BorrowCachedPrefab(hash);
        if (prefab == nullptr) return std::nullopt;
        return prefab->gpuRevision;
    }

    IPrefabRig* AcquirePrefabRig(uint64_t hash) const noexcept override {
        const ModelPrefab* prefabPtr = _manager.BorrowCachedPrefab(hash);
        if (prefabPtr == nullptr) return nullptr;
        const ModelPrefab& prefab = *prefabPtr;

        size_t totalJoints    = 0;
        size_t totalChannels  = 0;
        size_t totalKeyTimes  = 0;
        size_t totalKeyValues = 0;
        for (const auto& skel: prefab.skeletons) totalJoints += skel.joints.size();
        for (const auto& anim: prefab.animations) {
            totalChannels += anim.channels.size();
            for (const auto& ch: anim.channels) {
                totalKeyTimes  += ch.keyTimes.size();
                totalKeyValues += ch.keyValues.size();
            }
        }

        std::vector<PrefabNodeInfo>       nodes(prefab.nodes.size());
        std::vector<PrefabPartBoundsInfo> parts(prefab.parts.size());
        std::vector<PrefabSkeletonInfo>   skeletons(prefab.skeletons.size());
        std::vector<PrefabJointInfo>      joints(totalJoints);
        std::vector<PrefabAnimationInfo>  animations(prefab.animations.size());
        std::vector<PrefabChannelInfo>    channels(totalChannels);
        std::vector<float>                keyTimes(totalKeyTimes);
        std::vector<float>                keyValues(totalKeyValues);

        for (size_t i = 0; i < prefab.nodes.size(); ++i) {
            const auto& n = prefab.nodes[i];
            nodes[i]      = PrefabNodeInfo {
                .name           = String64(std::string_view(n.name)),
                .parentIndex    = n.parentIndex,
                .localTransform = n.localTransform,
                .hasMesh        = n.hasMesh,
            };
        }
        for (size_t i = 0; i < prefab.parts.size(); ++i) {
            const auto& p = prefab.parts[i];
            parts[i]      = PrefabPartBoundsInfo {
                .nodeIndex      = p.nodeIndex,
                .isSkinned      = p.isSkinned,
                .localTransform = p.localTransform,
                .localMin       = p.localMin,
                .localMax       = p.localMax,
            };
        }
        uint32_t jointCursor = 0;
        for (size_t i = 0; i < prefab.skeletons.size(); ++i) {
            const auto&    s     = prefab.skeletons[i];
            const uint32_t first = jointCursor;
            for (const auto& j: s.joints) {
                joints[jointCursor++] = PrefabJointInfo {
                    .name              = String64(std::string_view(j.name)),
                    .parentIndex       = j.parentIndex,
                    .nodeIndex         = j.nodeIndex,
                    .inverseBindMatrix = j.inverseBindMatrix,
                };
            }
            skeletons[i] = PrefabSkeletonInfo {
                .name   = String64(std::string_view(s.name)),
                .joints = {.first = first, .count = static_cast<uint32_t>(s.joints.size())},
            };
        }
        uint32_t chCursor   = 0;
        uint32_t timeCursor = 0;
        uint32_t valCursor  = 0;
        for (size_t i = 0; i < prefab.animations.size(); ++i) {
            const auto&    a       = prefab.animations[i];
            const uint32_t chFirst = chCursor;
            for (const auto& ch: a.channels) {
                const uint32_t tFirst = timeCursor;
                for (float t: ch.keyTimes) keyTimes[timeCursor++] = t;
                const uint32_t vFirst = valCursor;
                for (float v: ch.keyValues) keyValues[valCursor++] = v;
                channels[chCursor++] = PrefabChannelInfo {
                    .targetNodeIndex = ch.targetNodeIndex,
                    .path            = ch.path,
                    .interpolation   = ch.interpolation,
                    .keyTimes        = {.first = tFirst, .count = static_cast<uint32_t>(ch.keyTimes.size())},
                    .keyValues       = {.first = vFirst, .count = static_cast<uint32_t>(ch.keyValues.size())},
                };
            }
            animations[i] = PrefabAnimationInfo {
                .name     = String64(std::string_view(a.name)),
                .duration = a.duration,
                .channels = {.first = chFirst, .count = static_cast<uint32_t>(a.channels.size())},
            };
        }

        auto* rig = new (std::nothrow) PrefabRigCOM(
            prefab.gpuRevision,
            std::string(std::string_view(prefab.virtualPath)),
            std::move(nodes),
            std::move(parts),
            std::move(skeletons),
            std::move(joints),
            std::move(animations),
            std::move(channels),
            std::move(keyTimes),
            std::move(keyValues)
        );
        return static_cast<IPrefabRig*>(rig);
    }

    IArrayView<char>* ReadPrefabVirtualPath(uint64_t hash) const noexcept override {
        const ModelPrefab* prefab = _manager.BorrowCachedPrefab(hash);
        if (prefab == nullptr) return nullptr;
        const std::string_view sv(prefab->virtualPath);
        return MakeArrayView<char>(std::vector<char>(sv.begin(), sv.end()));
    }

    IArrayView<Entity>* Instantiate(uint64_t hash, const ChainInNode* spawnChain) noexcept override {
        return InstantiateWithRole<Physics::Pose, PrefabSpawnFlags, DrawFlags, MaterialID>(
            hash, spawnChain, SpawnBodyRole::Visual, false
        );
    }

    IArrayView<Entity>* InstantiateStatic(uint64_t hash, const ChainInNode* spawnChain) noexcept override {
        return InstantiateWithRole<
            Physics::Pose, PrefabSpawnFlags, DrawFlags, MaterialID,
            Physics::SurfaceMaterial, Physics::PhysicsMaterialID, Physics::CollisionFilter,
            Physics::MovingBroadphase, Physics::Sensor>(
            hash, spawnChain, SpawnBodyRole::Static, false
        );
    }

    IArrayView<Entity>* InstantiateDynamic(uint64_t hash, const ChainInNode* spawnChain) noexcept override {
        return InstantiateWithRole<
            Physics::Pose, Physics::DynamicMotion, PrefabSpawnFlags, DrawFlags, MaterialID,
            Physics::SurfaceMaterial, Physics::PhysicsMaterialID, Physics::CollisionFilter,
            Physics::Sensor>(
            hash, spawnChain, SpawnBodyRole::Dynamic, true
        );
    }

    IArrayView<Entity>* InstantiateKinematic(uint64_t hash, const ChainInNode* spawnChain) noexcept override {
        return InstantiateWithRole<
            Physics::Pose, PrefabSpawnFlags, DrawFlags, MaterialID,
            Physics::SurfaceMaterial, Physics::PhysicsMaterialID, Physics::CollisionFilter,
            Physics::Sensor>(
            hash, spawnChain, SpawnBodyRole::Kinematic, true
        );
    }

    Option<EnvironmentImageInfo> FindEnvironmentImage(StringView key) const noexcept override {
        if (!Valid(key)) return std::nullopt;
        const auto view = _manager.FindEnvironmentImage(Text(key));
        if (!view.has_value()) return std::nullopt;
        return EnvironmentImageInfo {
            .contentHash         = view->contentHash,
            .width               = view->width,
            .height              = view->height,
            .hasSun              = view->sun.has_value(),
            .hasLightingPanorama = !view->lightingRgba.empty(),
        };
    }

    Span<const float> EnvironmentPixels(StringView key) const noexcept override {
        if (!Valid(key)) return {};
        const auto view = _manager.FindEnvironmentImage(Text(key));
        if (!view.has_value()) return {};
        return {view->rgba.data(), view->rgba.size()};
    }

    bool UnloadPrefab(uint64_t hash) noexcept override {
        return _manager.UnloadPrefab(hash, _engine->Simulation());
    }

    void ClearCache() noexcept override {
        if (_engine == nullptr) return;
        _partBindings.clear();
        _manager.ClearCache(_engine->Simulation());
    }

    bool CacheEnvironmentImage(const ChainInNode* chain) noexcept override {
        const auto info = ReadNode<EnvironmentImageCacheInfo>(chain);
        if (!info.HasValue()) return false;
        const auto& desc = info.Value();
        if (!Valid(desc.key) || !Valid(desc.rgba) || !Valid(desc.lightingRgba)) return false;
        const uint64_t texels = uint64_t(desc.extent.width) * desc.extent.height;
        if (desc.key.size == 0 || texels == 0 || texels > std::numeric_limits<size_t>::max() / 4u ||
            desc.rgba.size != texels * 4u ||
            (desc.lightingRgba.size != 0 && desc.lightingRgba.size != desc.rgba.size)) {
            return false;
        }
        EnvironmentImage image;
        image.width       = desc.extent.width;
        image.height      = desc.extent.height;
        image.contentHash = desc.contentHash;
        image.rgba.assign(desc.rgba.data, desc.rgba.data + desc.rgba.size);
        if (desc.lightingRgba.size != 0) {
            image.lightingRgba.assign(desc.lightingRgba.data, desc.lightingRgba.data + desc.lightingRgba.size);
        }
        if (desc.sun.HasValue()) {
            image.sun    = desc.sun.Value();
            image.hasSun = true;
        }
        return _manager.CacheEnvironmentImage(Text(desc.key), std::move(image));
    }

    Option<EnvironmentImageCacheInfo> GetEnvironmentImage(StringView key) const noexcept override {
        if (!Valid(key)) return std::nullopt;
        const auto image = _manager.FindEnvironmentImage(Text(key));
        if (!image.has_value()) return std::nullopt;
        return EnvironmentImageCacheInfo {
            .key          = {},
            .extent       = {image->width, image->height},
            .rgba         = image->rgba,
            .lightingRgba = image->lightingRgba,
            .sun          = image->sun.has_value() ? Option<EnvironmentSun>(*image->sun) : Option<EnvironmentSun> {},
            .contentHash  = image->contentHash,
        };
    }

    Result<uint64_t> RegisterPrefab(const ChainInNode* chain) noexcept override {
        IGraphicsDevice* graphics   = _engine->Graphics();
        ISimulation*     simulation = _engine->Simulation();
        if (graphics == nullptr || simulation == nullptr) return Error::SubsystemFailure;

        const auto info = ReadNode<PrefabRegistrationInfo>(chain);
        if (!info.HasValue()) return info.Error();
        const auto& desc = info.Value();
        if (!Valid(desc.virtualPath) || !Valid(desc.nodes) || !Valid(desc.parts) || !Valid(desc.skeletons) ||
            !Valid(desc.joints) || !Valid(desc.animations) || !Valid(desc.channels) || !Valid(desc.keyTimes) ||
            !Valid(desc.keyValues) || !Valid(desc.lights) || !Valid(desc.csgModifiers)) {
            return Error::NullArgument;
        }
        if (desc.virtualPath.size == 0 || desc.virtualPath.size >= 256 || desc.nodes.size > INT32_MAX ||
            desc.skeletons.size > INT32_MAX || desc.parts.size > UINT32_MAX || desc.animations.size > UINT32_MAX ||
            desc.lights.size > UINT32_MAX) {
            return Error::InvalidArgument;
        }
        const uint64_t hash = PrefabHash(desc.virtualPath);
        if (_manager.BorrowCachedPrefab(hash) != nullptr) return Error::InvalidArgument;

        const auto validIndex = [](int32_t value, size_t count) noexcept {
            return value == -1 || (value >= 0 && static_cast<size_t>(value) < count);
        };
        const auto validSlice = [](AssetSlice value, size_t size) noexcept {
            return value.first <= size && value.count <= size - value.first;
        };

        for (size_t i = 0; i < desc.nodes.size; ++i) {
            int32_t parent = desc.nodes.data[i].parentIndex;
            if (!validIndex(parent, desc.nodes.size)) return Error::InvalidArgument;
            for (size_t hops = 0; parent >= 0; ++hops) {
                if (hops >= desc.nodes.size || !validIndex(parent, desc.nodes.size)) return Error::InvalidArgument;
                parent = desc.nodes.data[parent].parentIndex;
            }
        }
        for (const auto& skeleton: std::span<const PrefabSkeletonInfo>(desc.skeletons)) {
            if (!validSlice(skeleton.joints, desc.joints.size)) return Error::InvalidArgument;
            for (uint32_t j = 0; j < skeleton.joints.count; ++j) {
                const auto& joint = desc.joints.data[skeleton.joints.first + j];
                if (!validIndex(joint.nodeIndex, desc.nodes.size) || !validIndex(joint.parentIndex, skeleton.joints.count)) {
                    return Error::InvalidArgument;
                }
                int32_t parent = joint.parentIndex;
                for (uint32_t hops = 0; parent >= 0; ++hops) {
                    if (hops >= skeleton.joints.count || !validIndex(parent, skeleton.joints.count)) {
                        return Error::InvalidArgument;
                    }
                    parent = desc.joints.data[skeleton.joints.first + parent].parentIndex;
                }
            }
        }
        for (const auto& part: std::span<const PrefabPartInfo>(desc.parts)) {
            if (!validIndex(part.nodeIndex, desc.nodes.size) || !validIndex(part.skeletonIndex, desc.skeletons.size) ||
                (part.isSkinned && part.skeletonIndex < 0) || part.activeMorphCount > 4 ||
                !validSlice(part.csgModifiers, desc.csgModifiers.size)) {
                return Error::InvalidArgument;
            }
            if (part.collision.IsValid() && !simulation->HasTriangleMeshShape(part.collision)) {
                return Error::AssetNotCached;
            }
            if (part.additionalMeshCollision.IsValid()) {
                if (!part.collision.IsValid() && !part.useBoxForMeshCollider) return Error::InvalidArgument;
                if (!simulation->HasTriangleMeshShape(part.additionalMeshCollision)) return Error::AssetNotCached;
            }
            if (part.useBoxForMeshCollider && (!part.hasBoxCollider || part.collision.IsValid())) {
                return Error::InvalidArgument;
            }
            if (part.hasBoxCollider && (part.boxHalfExtents.x <= 0 || part.boxHalfExtents.y <= 0 || part.boxHalfExtents.z <= 0)) {
                return Error::InvalidArgument;
            }
            if (part.mesh != MeshBuffers {} && !part.mesh.Valid()) {
                return Error::AssetNotCached;
            }
            if (part.materialAsset != MaterialID {} && !graphics->GetMaterial(part.materialAsset).HasValue()) {
                return Error::AssetNotCached;
            }
        }
        for (const auto& clip: std::span<const PrefabAnimationInfo>(desc.animations)) {
            if (!validSlice(clip.channels, desc.channels.size) || !std::isfinite(clip.duration) || clip.duration < 0.0f) {
                return Error::InvalidArgument;
            }
        }
        for (const auto& channel: std::span<const PrefabChannelInfo>(desc.channels)) {
            if (!validIndex(channel.targetNodeIndex, desc.nodes.size) || channel.targetNodeIndex < 0 ||
                !validSlice(channel.keyTimes, desc.keyTimes.size) || !validSlice(channel.keyValues, desc.keyValues.size) ||
                channel.path > AnimationPathType::Weights || channel.interpolation > InterpolationType::CubicSpline) {
                return Error::InvalidArgument;
            }
            const uint64_t factor =
                (channel.interpolation == InterpolationType::CubicSpline && channel.path != AnimationPathType::Weights) ? 3u : 1u;
            const uint64_t count = uint64_t(channel.keyTimes.count) * factor;
            if (count == 0 || channel.keyValues.count % count != 0) return Error::InvalidArgument;
            const uint64_t width = channel.keyValues.count / count;
            if ((channel.path == AnimationPathType::Rotation && width != 4) ||
                ((channel.path == AnimationPathType::Translation || channel.path == AnimationPathType::Scale) && width != 3) ||
                width == 0) {
                return Error::InvalidArgument;
            }
            for (uint32_t k = 0; k < channel.keyTimes.count; ++k) {
                const float t = desc.keyTimes.data[channel.keyTimes.first + k];
                if (!std::isfinite(t) || t < 0.0f || (k > 0 && t <= desc.keyTimes.data[channel.keyTimes.first + k - 1])) {
                    return Error::InvalidArgument;
                }
            }
        }
        for (const auto& light: std::span<const PrefabLightInfo>(desc.lights)) {
            if (!validIndex(light.nodeIndex, desc.nodes.size)) return Error::InvalidArgument;
        }
        if (_nextPrefabGPURevision == 0) return Error::InvalidArgument;

        auto prefab                 = std::make_unique<ModelPrefab>();
        prefab->virtualPath         = String256(Text(desc.virtualPath));
        prefab->emissiveFactorScale = desc.emissiveFactorScale;
        prefab->maxTextureDimension = desc.maxTextureDimension;

        for (const auto& node: std::span<const PrefabNodeInfo>(desc.nodes)) {
            prefab->nodes.push_back({node.name, node.parentIndex, node.localTransform, node.hasMesh});
        }

        for (const auto& authored: std::span<const PrefabPartInfo>(desc.parts)) {
            ModelPart part;
            part.name          = authored.name;
            part.meshKey       = authored.meshKey;
            part.materialAsset = authored.materialAsset;
            part.mesh          = authored.mesh;

            if (part.materialAsset != MaterialID {}) {
                if (const auto traits = InspectTraits(*graphics, part.materialAsset)) {
                    part.materialTraits = *traits;
                }
            }

            part.localTransform      = authored.localTransform;
            part.jointOffset         = authored.jointOffset;
            part.isSkinned           = authored.isSkinned;
            part.nodeIndex           = authored.nodeIndex;
            part.skeletonIndex       = authored.skeletonIndex;
            part.morphOffset         = authored.morphOffset;
            part.activeMorphCount    = authored.activeMorphCount;
            part.defaultMorphWeights = authored.defaultMorphWeights;
            part.boundingRadius      = authored.boundingRadius;
            part.localMin            = authored.localMin;
            part.localMax            = authored.localMax;
            part.drawFlags           = authored.drawFlags;

            if (authored.csgModifiers.count != 0) {
                const auto* first = desc.csgModifiers.data + authored.csgModifiers.first;
                for (uint32_t k = 0; k < authored.csgModifiers.count; ++k) {
                    part.csgModifiers.push_back({first[k].operation, std::string(std::string_view(first[k].operandName))});
                }
            }
            if (authored.collision.IsValid()) part.meshCollider = authored.collision;
            if (authored.hasBoxCollider) part.boxCollider = MakePrefabBoxCollider(authored.boxHalfExtents, authored.boxCenter);
            if (authored.useBoxForMeshCollider) part.meshCollider = part.boxCollider;
            if (authored.additionalMeshCollision.IsValid()) {
                OwnedCompound combined;
                if (!std::holds_alternative<std::monostate>(part.meshCollider)) {
                    AppendPrefabCollider(combined, part.meshCollider);
                }
                combined.children.push_back(Physics::Placed<Physics::CollisionShapeID> {authored.additionalMeshCollision, {}});
                part.meshCollider = std::move(combined);
            }
            prefab->parts.push_back(std::move(part));
        }

        for (const auto& authored: std::span<const PrefabSkeletonInfo>(desc.skeletons)) {
            Skeleton skeleton;
            skeleton.name = authored.name;
            for (uint32_t j = 0; j < authored.joints.count; ++j) {
                const auto& joint = desc.joints.data[authored.joints.first + j];
                skeleton.joints.push_back({joint.name, joint.parentIndex, joint.nodeIndex, joint.inverseBindMatrix});
            }
            prefab->skeletons.push_back(std::move(skeleton));
        }
        for (const auto& authored: std::span<const PrefabAnimationInfo>(desc.animations)) {
            AnimationClip clip;
            clip.name     = authored.name;
            clip.duration = authored.duration;
            for (uint32_t c = 0; c < authored.channels.count; ++c) {
                const auto& source = desc.channels.data[authored.channels.first + c];
                AnimationChannel channel;
                channel.targetNodeIndex = source.targetNodeIndex;
                channel.path            = source.path;
                channel.interpolation   = source.interpolation;
                if (source.keyTimes.count != 0) {
                    channel.keyTimes.assign(desc.keyTimes.data + source.keyTimes.first,
                                            desc.keyTimes.data + source.keyTimes.first + source.keyTimes.count);
                }
                if (source.keyValues.count != 0) {
                    channel.keyValues.assign(desc.keyValues.data + source.keyValues.first,
                                             desc.keyValues.data + source.keyValues.first + source.keyValues.count);
                }
                clip.channels.push_back(std::move(channel));
            }
            prefab->animations.push_back(std::move(clip));
        }
        for (const auto& light: std::span<const PrefabLightInfo>(desc.lights)) {
            prefab->lights.push_back({light.name, light.nodeIndex, light.type, light.color, light.intensity,
                                      light.range, light.innerConeAngle, light.outerConeAngle});
        }

        // All validation passed — transfer RAII GPU ownership once right before caching.
        prefab->gpuRevision = _nextPrefabGPURevision++;
        prefab->RebuildPrimitiveOwnership(*_engine, _engine->Graphics()->DeviceGeneration());
        _manager.CachePrefab(hash, std::move(prefab));
        return hash;
    }

    Result<uint64_t> ReplacePrefabGPUResources(const ChainInNode* chain) noexcept override {
        IGraphicsDevice* graphics = _engine->Graphics();
        IEntities*       entities = _engine->Entities();
        if (graphics == nullptr || entities == nullptr) return Error::SubsystemFailure;

        const auto info = ReadNode<PrefabGPUReplacementInfo>(chain);
        if (!info.HasValue()) return info.Error();
        const auto& desc = info.Value();
        if (!Valid(desc.parts)) return Error::NullArgument;

        ModelPrefab* prefab = _manager.BorrowCachedPrefab(desc.hash);
        if (prefab == nullptr) return Error::AssetNotCached;
        if (desc.deviceGeneration != _engine->Graphics()->DeviceGeneration() || desc.expectedRevision != prefab->gpuRevision ||
            desc.parts.size != prefab->parts.size() || _nextPrefabGPURevision == 0) {
            return Error::InvalidArgument;
        }

        const bool sameDeviceLive = prefab->gpu.IsLive();

        std::unordered_set<BufferID>   oldBuffers;
        std::unordered_set<MaterialID> oldMaterials;
        if (sameDeviceLive) {
            for (const BufferID b: prefab->gpu.buffers) oldBuffers.insert(b);
            for (const MaterialID m: prefab->gpu.materials) oldMaterials.insert(m);
        }

        struct PartReplacement {
            const PrefabPartGPUInfo* incoming    = nullptr;
            MaterialID               oldMaterial {};
        };

        std::vector<CachedMaterialTraits>                  nextTraits;
        nextTraits.reserve(desc.parts.size);
        std::vector<uint32_t>                              keepMorphOffsets;
        std::unordered_map<PrefabPartID, PartReplacement>  replacements;

        // Complete validation before any mutation or retirement.
        for (size_t i = 0; i < desc.parts.size; ++i) {
            const auto& part = desc.parts.data[i];
            const auto& old  = prefab->parts[i];
            if (!part.meshKey.IsValid() || !part.mesh.Valid() || part.material == MaterialID {} ||
                part.meshKey != old.meshKey || part.activeMorphCount != old.activeMorphCount) {
                return Error::InvalidArgument;
            }
            const auto traits = InspectTraits(*graphics, part.material);
            if (!traits.has_value()) return Error::InvalidArgument;

            if (sameDeviceLive) {
                for (const BufferID fresh: {part.mesh.positions, part.mesh.tangentFrames, part.mesh.surfaces, part.mesh.skin,
                                            part.mesh.indices, part.mesh.meshlets, part.mesh.meshletVertices, part.mesh.meshletTriangles}) {
                    if (fresh != BufferID {} && oldBuffers.contains(fresh)) {
                        return Error::InvalidArgument;
                    }
                }
                if (oldMaterials.contains(part.material)) {
                    return Error::InvalidArgument;
                }
            }
            if (!replacements.emplace(part.meshKey, PartReplacement {.incoming = &part, .oldMaterial = old.materialAsset}).second) {
                return Error::InvalidArgument;
            }
            nextTraits.push_back(*traits);
            if (part.activeMorphCount > 0) {
                keepMorphOffsets.push_back(part.morphOffset);
            }
        }

        // Move prior RAII GPU ownership out and release it (preserving any
        // explicitly reused morph offsets) before installing the new owner.
        PrefabGPUOwnership prevGpu = std::move(prefab->gpu);
        prevGpu.Release(keepMorphOffsets);

        for (const auto& [packed, partKey]: _partBindings) {
            const auto it = replacements.find(partKey);
            if (it == replacements.end()) continue;
            const Entity entity = Entity::Unpack(packed);
            if (!entities->IsAlive(entity)) continue;
            auto* mesh = entities->Get<Components::MeshComponent>(entity);
            if (mesh == nullptr) continue;
            const auto& part = *it->second.incoming;
            mesh->buffers    = part.mesh;
            if (mesh->materialAsset == it->second.oldMaterial) {
                mesh->materialAsset = part.material;
            }
            if (auto* morph = entities->Get<Components::MorphTargetComponent>(entity)) {
                morph->offset          = part.morphOffset;
                morph->activeCount     = part.activeMorphCount;
                morph->morphDeltaCount = part.activeMorphCount * part.mesh.vertexCount;
            }
            if (auto* skin = entities->Get<Components::SkeletalMeshComponent>(entity)) {
                if (sameDeviceLive && skin->skinnedScratch != BufferID {}) {
                    graphics->DestroyBuffer(skin->skinnedScratch);
                }
                skin->skinnedScratch     = BufferID {};
                skin->scratchVertexCount = 0;
            }
        }

        for (size_t i = 0; i < desc.parts.size; ++i) {
            const auto& part      = desc.parts.data[i];
            auto&       target    = prefab->parts[i];
            target.mesh           = part.mesh;
            target.materialAsset  = part.material;
            target.materialTraits = nextTraits[i];
            target.morphOffset    = part.morphOffset;
        }

        prefab->gpuRevision = _nextPrefabGPURevision++;
        prefab->RebuildPrimitiveOwnership(*_engine, desc.deviceGeneration);
        return prefab->gpuRevision;
    }

  private:
    static void OnEntityCleanupThunk(void* userdata, Span<const Entity> pendingDestroy, bool clearAll) noexcept {
        if (userdata != nullptr) {
            static_cast<AssetLibraryCOM*>(userdata)->OnEntityCleanup(pendingDestroy, clearAll);
        }
    }

    void OnEntityCleanup(Span<const Entity> pendingDestroy, bool clearAll) noexcept {
        if (clearAll) {
            _partBindings.clear();
            return;
        }
        for (size_t i = 0; i < pendingDestroy.size; ++i) {
            _partBindings.erase(pendingDestroy.data[i].Pack());
        }
    }

    template <typename... AllowedSlices>
    auto InstantiateWithRole(
        uint64_t           hash,
        const ChainInNode* spawnChain,
        SpawnBodyRole      role,
        bool               forceBoxColliders
    ) noexcept -> IArrayView<Entity>* {
        IGraphicsDevice* graphics   = _engine->Graphics();
        IEntities*       entities   = _engine->Entities();
        ISimulation*     simulation = _engine->Simulation();
        if (graphics == nullptr || entities == nullptr || simulation == nullptr) return nullptr;

        const auto params = UnpackSpawnParams<AllowedSlices...>(role, forceBoxColliders, spawnChain, *graphics);
        if (!params.has_value()) return nullptr;

        const ModelPrefab* prefab = _manager.BorrowCachedPrefab(hash);
        if (prefab == nullptr) return nullptr;

        std::vector<std::pair<Entity, PrefabPartID>> partBindings;
        std::vector<Entity> spawned = InstantiatePrefab(*graphics, *entities, *simulation, *prefab, *params, &partBindings);
        for (const auto& [entity, key]: partBindings) {
            _partBindings[entity.Pack()] = key;
        }
        return MakeArrayView<Entity>(std::move(spawned));
    }

    IEngine*                                 _engine                = nullptr;
    IEntityLifecycle*                        _lifecycle             = nullptr;
    uint64_t                                 _cleanupToken          = 0;
    uint64_t                                 _nextPrefabGPURevision = 1;
    AssetManager                             _manager {};
    std::unordered_map<uint64_t, PrefabPartID> _partBindings;
};

} // namespace

auto CreateAssetLibrary(IEngine& engine) noexcept -> COM::Ref<IAssetLibrary> {
    auto* instance = new (std::nothrow) AssetLibraryCOM(engine);
    if (instance == nullptr) return {};
    return COM::Ref<IAssetLibrary>::Adopt(static_cast<IAssetLibrary*>(instance));
}


} // namespace ZHLN::Assets
