// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/COM/IAssetLibrary.hpp
//
// Assets as the public API sees them. ModelPrefab holds std::vector, Jolt shape
// references and a deleted copy constructor, so the prefab itself never crosses:
// the caller names a prefab by the hash of its virtual path, asks the library
// what is in it, and asks the library to spawn it. Spawn options cross via
// reflected ChainInNode lists.
//
// This library generates no geometry. There is no primitive spawn here and no
// shape descriptor: a caller that wants a box builds the box's vertices
// (<Geometry/GeometryPrimitives.hpp>), uploads the streams through
// COM::IGraphicsDevice::UploadMesh, and composes the entity itself, exactly as
// it would for an imported asset. What stays here is the cache and the prefab
// instancer, which only ever copies what it was handed.
//
// There is no file surface here. The library caches what an importer already
// decoded -- it does not mount, resolve, open or read anything, and it cannot
// be handed a provider. A host opens its own bytes through
// COM::IAssetFileProvider, hands them to COM::IAssetImporters, and this library
// only ever sees the registered result. That is why a prefab is named by hash:
// the hash is the cache key, and computing it from a path is the host's job.
//
// Queries and spawn calls return handles/options directly (`Entity {}`, an
// empty entity span, a null raw pointer, `std::nullopt`) because callers
// branch only on presence. Cache mutators that validate caller-authored GPU
// registrations (`RegisterPrefab`, `ReplacePrefabGPUResources`) return typed
// `COM::Result<uint64_t>` so validation failures propagate explicitly without
// relying on an engine-internal error sink.

#include <Zahlen/COM/Types.hpp>
#include <Zahlen/COM/AssetTypes.hpp>
#include <Zahlen/Render/EnvironmentImage.hpp>
#include <Zahlen/Asset/AssetID.hpp>
#include <Zahlen/Render/RenderIDs.hpp>
#include <Zahlen/Physics/PhysicsIDs.hpp>
#include <Zahlen/Core/COM/ArrayView.hpp>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Core/COM/Contract.hpp>
#include <Zahlen/Core/COM/IObject.hpp>
#include <Zahlen/Core/COM/Ref.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/Math/Vec4.hpp>
#include <Zahlen/Physics/PhysicsShapes.hpp>
#include <Zahlen/Physics/PhysicsValues.hpp>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace ZHLN::COM {

struct IAssetImporter;

template <typename T>
concept PrefabVisualSlice =
    std::same_as<std::remove_cvref_t<T>, Physics::Pose> ||
    std::same_as<std::remove_cvref_t<T>, DrawFlags> ||
    std::same_as<std::remove_cvref_t<T>, ZHLN::MaterialID> ||
    std::same_as<std::remove_cvref_t<T>, PrefabSpawnFlags>;

template <typename T>
concept PrefabStaticSlice =
    PrefabVisualSlice<T> || Physics::StaticBodyModifier<T>;

template <typename T>
concept PrefabKinematicSlice =
    PrefabVisualSlice<T> || Physics::RigidBodyModifier<T>;

template <typename T>
concept PrefabDynamicSlice =
    PrefabVisualSlice<T> ||
    std::same_as<std::remove_cvref_t<T>, Physics::DynamicMotion> ||
    Physics::RigidBodyModifier<T>;

// Refcounted read-only snapshot of a cached prefab's node hierarchy, part
// bounds, skeletons, and animation clips owned by the engine DSO.
struct IPrefabRig : IObject {
    [[nodiscard]] virtual uint64_t                         Revision() const noexcept = 0;
    [[nodiscard]] virtual StringView                       VirtualPath() const noexcept = 0;
    [[nodiscard]] virtual Span<const PrefabNodeInfo>       Nodes() const noexcept = 0;
    [[nodiscard]] virtual Span<const PrefabPartBoundsInfo> Parts() const noexcept = 0;
    [[nodiscard]] virtual Span<const PrefabSkeletonInfo>   Skeletons() const noexcept = 0;
    [[nodiscard]] virtual Span<const PrefabJointInfo>      Joints() const noexcept = 0;
    [[nodiscard]] virtual Span<const PrefabAnimationInfo>  Animations() const noexcept = 0;
    [[nodiscard]] virtual Span<const PrefabChannelInfo>    Channels() const noexcept = 0;
    [[nodiscard]] virtual Span<const float>                KeyTimes() const noexcept = 0;
    [[nodiscard]] virtual Span<const float>                KeyValues() const noexcept = 0;

  protected:
    ~IPrefabRig() = default;
};

static_assert(AuditInterfaceABI<IPrefabRig>(), "IPrefabRig violates the COM ABI rules.");

// What a cached prefab contains, without handing over the prefab. Enough to
// size a scene, drive an asset browser or assert in a test.
struct PrefabInfo {
    uint64_t hash           = 0;
    uint32_t partCount      = 0;
    uint32_t nodeCount      = 0;
    uint32_t skeletonCount  = 0;
    uint32_t animationCount = 0;
    uint32_t lightCount     = 0;
    // Largest per-part bounding radius, in metres. Zero for an empty prefab.
    float boundingRadius = 0.0F;
    float emissiveFactorScale = 100.0f;
    uint32_t maxTextureDimension = 1024;
    // False after device invalidation until replacement succeeds.
    bool gpuResourcesReady = true;
    uint64_t gpuDeviceGeneration = 0;
    uint64_t gpuRevision = 0;
};

static_assert(std::is_standard_layout_v<PrefabInfo> && std::is_trivially_copyable_v<PrefabInfo>);

struct EnvironmentImageInfo {
    uint64_t contentHash = 0;
    uint32_t width       = 0;
    uint32_t height      = 0;
    bool     hasSun      = false;
    // True when a sunless panorama was prepared for lighting; the visible sky
    // is always the original.
    bool hasLightingPanorama = false;
};

static_assert(std::is_standard_layout_v<EnvironmentImageInfo> && std::is_trivially_copyable_v<EnvironmentImageInfo>);

struct IAssetLibrary : IObject {
    // Deterministic 64-bit asset/material key for a name or path.
    virtual AssetID AssetHash(StringView name) const noexcept = 0;

    // The cache key for a virtual path. Pure function of the string, so a
    // caller can compute it once and keep it.
    virtual uint64_t PrefabHash(StringView virtualPath) const noexcept = 0;

    virtual bool HasPrefab(uint64_t hash) const noexcept = 0;

    virtual Option<PrefabInfo> DescribePrefab(uint64_t hash) const noexcept = 0;

    // Bounds or nothing; a prefab that is not cached has no bounds to report.
    virtual Option<PrefabBoundsInfo> GetPrefabBounds(uint64_t hash) const noexcept = 0;
    virtual Option<uint64_t>         PrefabRevision(uint64_t hash) const noexcept = 0;

    // Null when nothing is cached under `hash`.
    virtual IPrefabRig* AcquirePrefabRig(uint64_t hash) const noexcept = 0;

    // A refcounted view over the prefab's cached virtual path bytes, or null
    // when nothing is cached under `hash`.
    virtual IArrayView<char>* ReadPrefabVirtualPath(uint64_t hash) const noexcept = 0;

    // Spawns the cached prefab in the chosen physics role and returns a
    // refcounted view of the entities it created (root first, followed by part
    // and light entities). PrefabSpawnFlags::None (= 0) is the default when no
    // PrefabSpawnFlags slice is passed: Animate, EmissiveVirtualLights, and
    // BoxColliders are opt-in, while InstantiateDynamic always enables box
    // colliders regardless of flags.
    // - Instantiate:          visual-only (no physics bodies created).
    // - InstantiateStatic:    authored static colliders (or part OBBs when
    //                            PrefabSpawnFlags::BoxColliders is set).
    // - InstantiateDynamic:   dynamic rigid bodies (part OBBs always on).
    // - InstantiateKinematic: kinematic rigid bodies.
    // Null view when the prefab is not cached or the spawn chain is rejected.
    virtual IArrayView<Entity>* Instantiate(
        uint64_t hash, const ChainInNode* spawnChain) noexcept = 0;
    virtual IArrayView<Entity>* InstantiateStatic(
        uint64_t hash, const ChainInNode* spawnChain) noexcept = 0;
    virtual IArrayView<Entity>* InstantiateDynamic(
        uint64_t hash, const ChainInNode* spawnChain) noexcept = 0;
    virtual IArrayView<Entity>* InstantiateKinematic(
        uint64_t hash, const ChainInNode* spawnChain) noexcept = 0;

    virtual Option<EnvironmentImageInfo> FindEnvironmentImage(StringView key) const noexcept = 0;

    // Borrowed linear RGBA floats owned by the cache: valid until the cache is
    // cleared or the engine is destroyed. Empty when the key is unknown.
    virtual Span<const float> EnvironmentPixels(StringView key) const noexcept = 0;

    // Unloads a single cached prefab, releasing its owned GPU buffers, morph
    // delta slices, default material bindings (when on the current device
    // generation), and any triangle-mesh collision shapes no longer referenced
    // by another cached prefab. Returns false if `hash` is not cached.
    virtual bool UnloadPrefab(uint64_t hash) noexcept = 0;
    virtual void ClearCache() noexcept = 0;
    virtual bool CacheEnvironmentImage(const ChainInNode* chain) noexcept = 0;
    virtual Option<EnvironmentImageCacheInfo> GetEnvironmentImage(StringView key) const noexcept = 0;
    // Copies flat data. Cached prefab GPU resources (buffers, morph ranges, and
    // registered part materialAsset handles) become cache-owned on success.
    // Do not destroy transferred resources independently after success.
    virtual Result<uint64_t> RegisterPrefab(const ChainInNode* chain) noexcept = 0;

    // Validates every part before rebinding live MeshComponents and retiring
    // old GPU resources. CPU nodes, colliders, animations and prefab address
    // remain unchanged. Live buffers, un-overridden materialAsset IDs, morph
    // offsets and scratch buffers are rebound; animated weights and joint
    // palette offsets are retained. Returns the new monotonic revision.
    virtual Result<uint64_t> ReplacePrefabGPUResources(const ChainInNode* chain) noexcept = 0;

    // --- Ergonomics: compiled in the consumer's TU, never in the library ---

    auto MaterialHash(StringView name) const noexcept -> MaterialID {
        return MaterialID {AssetHash(name).raw};
    }

    // Cache conveniences, not file seams: both work from a hash the caller
    // already has, or from a path string that is only ever hashed -- neither
    // opens anything.
    // An empty Ref when the prefab is not cached.
    auto ReadPrefabRig(uint64_t hash) const noexcept -> Ref<IPrefabRig> {
        return Ref<IPrefabRig>::Adopt(AcquirePrefabRig(hash));
    }

    // The cache key, or zero when nothing is cached under that path.
    auto FindPrefab(StringView virtualPath) const noexcept -> uint64_t {
        const uint64_t hash = PrefabHash(virtualPath);
        return HasPrefab(hash) ? hash : 0;
    }

    // Empty when nothing is cached under `hash`.
    auto PrefabVirtualPath(uint64_t hash) const -> std::string {
        return CollectStringView(ReadPrefabVirtualPath(hash));
    }

    template <PrefabVisualSlice... Slices>
    auto Instantiate(uint64_t hash, const Slices&... slices) -> std::vector<Entity> {
        const auto chain = InChain(slices...);
        return CollectArrayView<Entity>(Instantiate(hash, static_cast<const ChainInNode*>(chain)));
    }

    template <PrefabStaticSlice... Slices>
        requires (!((std::same_as<std::remove_cvref_t<Slices>, Physics::SurfaceMaterial> || ...) &&
                    (std::same_as<std::remove_cvref_t<Slices>, Physics::PhysicsMaterialID> || ...)))
    auto InstantiateStatic(uint64_t hash, const Slices&... slices) -> std::vector<Entity> {
        const auto chain = InChain(slices...);
        return CollectArrayView<Entity>(InstantiateStatic(hash, static_cast<const ChainInNode*>(chain)));
    }

    template <PrefabDynamicSlice... Slices>
        requires (!((std::same_as<std::remove_cvref_t<Slices>, Physics::SurfaceMaterial> || ...) &&
                    (std::same_as<std::remove_cvref_t<Slices>, Physics::PhysicsMaterialID> || ...)))
    auto InstantiateDynamic(uint64_t hash, const Slices&... slices) -> std::vector<Entity> {
        const auto chain = InChain(slices...);
        return CollectArrayView<Entity>(InstantiateDynamic(hash, static_cast<const ChainInNode*>(chain)));
    }

    template <PrefabKinematicSlice... Slices>
        requires (!((std::same_as<std::remove_cvref_t<Slices>, Physics::SurfaceMaterial> || ...) &&
                    (std::same_as<std::remove_cvref_t<Slices>, Physics::PhysicsMaterialID> || ...)))
    auto InstantiateKinematic(uint64_t hash, const Slices&... slices) -> std::vector<Entity> {
        const auto chain = InChain(slices...);
        return CollectArrayView<Entity>(InstantiateKinematic(hash, static_cast<const ChainInNode*>(chain)));
    }

    auto CacheEnvironmentImage(StringView key, const EnvironmentImage& img) noexcept -> bool {
        return CacheEnvironmentImage(InChain(EnvironmentImageCacheInfo {
            .key          = key,
            .extent       = {.width = img.width, .height = img.height},
            .rgba         = Span<const float>(img.rgba.data(), img.rgba.size()),
            .lightingRgba = Span<const float>(img.lightingRgba.data(), img.lightingRgba.size()),
            .sun          = img.hasSun ? Option<EnvironmentSun>(img.sun) : Option<EnvironmentSun> {},
            .contentHash  = img.contentHash,
        }));
    }

protected:
    ~IAssetLibrary() = default;
};

static_assert(AuditInterfaceABI<IAssetLibrary>(), "IAssetLibrary violates the COM ABI rules.");

template <>
struct InterfaceContract<IAssetLibrary> {
    [[nodiscard]] static consteval auto Hash() noexcept -> uint64_t {
        return CombinedContractHash<
            IAssetLibrary,
            IPrefabRig,
            IArrayView<char>,
            IArrayView<Entity>>();
    }
};

} // namespace ZHLN::COM
