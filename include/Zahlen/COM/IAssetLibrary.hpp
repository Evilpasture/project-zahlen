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
// (<Zahlen/Render/GeometryPrimitives.hpp>), uploads the streams through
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
#include <Zahlen/Render/IDs.hpp>
#include <Zahlen/Physics/IDs.hpp>
#include <Zahlen/Core/COM/ArrayView.hpp>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Core/COM/Contract.hpp>
#include <Zahlen/Core/COM/IObject.hpp>
#include <Zahlen/Core/COM/Ref.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/Math/Vec4.hpp>
#include <Zahlen/Physics/Shapes.hpp>
#include <Zahlen/Physics/Values.hpp>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace ZHLN {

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
struct IPrefabRig : COM::IObject {
    [[nodiscard]] virtual uint64_t                         Revision() const noexcept = 0;
    [[nodiscard]] virtual COM::StringView                       VirtualPath() const noexcept = 0;
    [[nodiscard]] virtual COM::Span<const PrefabNodeInfo>       Nodes() const noexcept = 0;
    [[nodiscard]] virtual COM::Span<const PrefabPartBoundsInfo> Parts() const noexcept = 0;
    [[nodiscard]] virtual COM::Span<const PrefabSkeletonInfo>   Skeletons() const noexcept = 0;
    [[nodiscard]] virtual COM::Span<const PrefabJointInfo>      Joints() const noexcept = 0;
    [[nodiscard]] virtual COM::Span<const PrefabAnimationInfo>  Animations() const noexcept = 0;
    [[nodiscard]] virtual COM::Span<const PrefabChannelInfo>    Channels() const noexcept = 0;
    [[nodiscard]] virtual COM::Span<const float>                KeyTimes() const noexcept = 0;
    [[nodiscard]] virtual COM::Span<const float>                KeyValues() const noexcept = 0;

  protected:
    ~IPrefabRig() = default;
};

static_assert(COM::AuditInterfaceABI<IPrefabRig>(), "IPrefabRig violates the COM ABI rules.");

// What a cached prefab contains, without handing over the prefab. Enough to
// size a scene, drive an asset browser or assert in a test.
struct PrefabInfo {
    PrefabID id {};
    uint32_t partCount      = 0;
    uint32_t nodeCount      = 0;
    uint32_t skeletonCount  = 0;
    uint32_t animationCount = 0;
    uint32_t lightCount     = 0;
    // Largest per-part bounding radius, in metres. Zero for an empty prefab.
    float boundingRadius = 0.0F;
    float emissiveFactorScale = 100.0f;
    uint32_t maxTextureDimension = 1024;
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

struct IAssetLibrary : COM::IObject {
    // Deterministic 64-bit prefab-part key for a name or path.
    virtual PrefabPartID AssetHash(COM::StringView name) const noexcept = 0;

    // Look up a currently cached prefab by virtual path in the internal dedup
    // table. Returns invalid PrefabID{} when absent; callers never compute or
    // persist a path hash. Unloading invalidates previously returned IDs.
    virtual PrefabID FindPrefab(COM::StringView virtualPath) const noexcept = 0;

    virtual bool HasPrefab(PrefabID id) const noexcept = 0;

    virtual COM::Option<PrefabInfo> DescribePrefab(PrefabID id) const noexcept = 0;

    // Bounds or nothing; a prefab that is not cached (or stale) has no bounds.
    virtual COM::Option<PrefabBoundsInfo> GetPrefabBounds(PrefabID id) const noexcept = 0;
    virtual COM::Option<uint64_t>         PrefabRevision(PrefabID id) const noexcept = 0;

    // Null when nothing live is cached under `id`.
    virtual IPrefabRig* AcquirePrefabRig(PrefabID id) const noexcept = 0;

    // A refcounted view over the prefab's cached virtual path bytes, or null
    // when nothing live is cached under `id`.
    virtual COM::IArrayView<char>* ReadPrefabVirtualPath(PrefabID id) const noexcept = 0;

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
    virtual COM::IArrayView<Entity>* Instantiate(
        PrefabID id, const COM::ChainInNode* spawnChain) noexcept = 0;
    virtual COM::IArrayView<Entity>* InstantiateStatic(
        PrefabID id, const COM::ChainInNode* spawnChain) noexcept = 0;
    virtual COM::IArrayView<Entity>* InstantiateDynamic(
        PrefabID id, const COM::ChainInNode* spawnChain) noexcept = 0;
    virtual COM::IArrayView<Entity>* InstantiateKinematic(
        PrefabID id, const COM::ChainInNode* spawnChain) noexcept = 0;

    virtual COM::Option<EnvironmentImageInfo> FindEnvironmentImage(COM::StringView key) const noexcept = 0;

    // Borrowed linear RGBA floats owned by the cache: valid until the cache is
    // cleared or the engine is destroyed. Empty when the key is unknown.
    virtual COM::Span<const float> EnvironmentPixels(COM::StringView key) const noexcept = 0;

    // Unloads a single cached prefab, bumping its slot generation so stale
    // PrefabIDs never alias future registrations, releasing its owned GPU
    // buffers, morph delta slices, default material bindings (when on the
    // current device generation), and any triangle-mesh collision shapes no
    // longer referenced by another cached prefab. Returns false if `id` is
    // invalid, stale, or not cached.
    virtual bool UnloadPrefab(PrefabID id) noexcept = 0;
    virtual void ClearCache() noexcept = 0;
    virtual bool CacheEnvironmentImage(const COM::ChainInNode* chain) noexcept = 0;
    virtual COM::Option<EnvironmentImageCacheInfo> GetEnvironmentImage(COM::StringView key) const noexcept = 0;
    // Copies flat data. Cached prefab GPU resources (buffers, morph ranges, and
    // registered part materialAsset handles) become cache-owned on success.
    // Do not destroy transferred resources independently after success.
    virtual COM::Result<PrefabID> RegisterPrefab(const COM::ChainInNode* chain) noexcept = 0;

    // Validates every part before rebinding live MeshComponents and retiring
    // old GPU resources. CPU nodes, colliders, animations and prefab identity
    // remain unchanged. Live buffers, un-overridden materialAsset IDs, morph
    // offsets and scratch buffers are rebound; animated weights and joint
    // palette offsets are retained. Returns the new monotonic revision.
    virtual COM::Result<uint64_t> ReplacePrefabGPUResources(const COM::ChainInNode* chain) noexcept = 0;

    // --- Inline bridge: compiled in the consumer's TU, never on the wire -----

    // An empty Ref when the prefab is not cached.
    auto ReadPrefabRig(PrefabID id) const noexcept -> COM::Ref<IPrefabRig> {
        return COM::Ref<IPrefabRig>::Adopt(AcquirePrefabRig(id));
    }

    // Empty when nothing is cached under `id`.
    auto PrefabVirtualPath(PrefabID id) const -> std::string {
        return COM::CollectStringView(ReadPrefabVirtualPath(id));
    }

    template <PrefabVisualSlice... Slices>
    auto Instantiate(PrefabID id, const Slices&... slices) -> std::vector<Entity> {
        const auto chain = COM::InChain(slices...);
        return COM::CollectArrayView<Entity>(Instantiate(id, static_cast<const COM::ChainInNode*>(chain)));
    }

    // One-shot convenience returning only the spawned root Entity (or null).
    template <PrefabVisualSlice... Slices>
    auto InstantiateRoot(PrefabID id, const Slices&... slices) -> Entity {
        const auto parts = Instantiate(id, slices...);
        return parts.empty() ? Entity {} : parts.front();
    }

    template <PrefabStaticSlice... Slices>
        requires (!((std::same_as<std::remove_cvref_t<Slices>, Physics::SurfaceMaterial> || ...) &&
                    (std::same_as<std::remove_cvref_t<Slices>, Physics::PhysicsMaterialID> || ...)))
    auto InstantiateStatic(PrefabID id, const Slices&... slices) -> std::vector<Entity> {
        const auto chain = COM::InChain(slices...);
        return COM::CollectArrayView<Entity>(InstantiateStatic(id, static_cast<const COM::ChainInNode*>(chain)));
    }

    template <PrefabDynamicSlice... Slices>
        requires (!((std::same_as<std::remove_cvref_t<Slices>, Physics::SurfaceMaterial> || ...) &&
                    (std::same_as<std::remove_cvref_t<Slices>, Physics::PhysicsMaterialID> || ...)))
    auto InstantiateDynamic(PrefabID id, const Slices&... slices) -> std::vector<Entity> {
        const auto chain = COM::InChain(slices...);
        return COM::CollectArrayView<Entity>(InstantiateDynamic(id, static_cast<const COM::ChainInNode*>(chain)));
    }

    template <PrefabKinematicSlice... Slices>
        requires (!((std::same_as<std::remove_cvref_t<Slices>, Physics::SurfaceMaterial> || ...) &&
                    (std::same_as<std::remove_cvref_t<Slices>, Physics::PhysicsMaterialID> || ...)))
    auto InstantiateKinematic(PrefabID id, const Slices&... slices) -> std::vector<Entity> {
        const auto chain = COM::InChain(slices...);
        return COM::CollectArrayView<Entity>(InstantiateKinematic(id, static_cast<const COM::ChainInNode*>(chain)));
    }

    auto CacheEnvironmentImage(COM::StringView key, const EnvironmentImage& img) noexcept -> bool {
        return CacheEnvironmentImage(COM::InChain(EnvironmentImageCacheInfo {
            .key          = key,
            .extent       = {.width = img.width, .height = img.height},
            .rgba         = COM::Span<const float>(img.rgba.data(), img.rgba.size()),
            .lightingRgba = COM::Span<const float>(img.lightingRgba.data(), img.lightingRgba.size()),
            .sun          = img.hasSun ? COM::Option<EnvironmentSun>(img.sun) : COM::Option<EnvironmentSun> {},
            .contentHash  = img.contentHash,
        }));
    }

protected:
    ~IAssetLibrary() = default;
};

static_assert(COM::AuditInterfaceABI<IAssetLibrary>(), "IAssetLibrary violates the COM ABI rules.");

} // namespace ZHLN

namespace ZHLN::COM {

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
