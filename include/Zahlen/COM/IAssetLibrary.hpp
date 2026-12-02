// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/COM/IAssetLibrary.hpp
//
// Assets and scene-owned primitives as the public API sees them. ModelPrefab
// holds std::vector, Jolt shape references and a deleted copy constructor, so
// the prefab itself never crosses: the caller names a prefab by the hash of its
// virtual path, asks the library what is in it, and asks the library to spawn
// it. Spawn options and procedural primitive descriptors cross via reflected
// ChainInNode lists.
//
// There is no file surface here. The library caches what an importer already
// decoded -- it does not mount, resolve, open or read anything, and it cannot
// be handed a provider. A host opens its own bytes through
// COM::IAssetFileProvider, hands them to COM::IAssetImporters, and this library
// only ever sees the registered result. That is why a prefab is named by hash:
// the hash is the cache key, and computing it from a path is the host's job.
//
// Handles, not results. Every member here that could be written as
// `Result<Handle>` returns the handle itself, and the miss is the handle's own
// invalid state -- `Entity {}`, a `Spawned<T>` whose entity or body is invalid,
// a null raw pointer, a zero hash. Callers ask `if (!entity)`, the same way
// they already treat any other ID in the engine, instead of threading an error
// code through their own signatures for a case they cannot act on differently.
// Nothing is lost when it does fail: COM::IAssetLibrary is the only place that
// decides *why*, and it records that detail in the engine's error sink
// (m_errors->RecordDetail, channel Engine.Assets) before returning the invalid
// handle, so a diagnostic is still one `--log` away.
//
// Handles are identifiers into engine-owned state, not owned resources: the
// world owns the entity, the prefab cache owns the mesh, the rig is refcounted
// by the cache. Dropping one frees nothing and breaks nothing, so no member
// of IAssetLibrary is `[[nodiscard]]` -- a caller that does not care where it goes
// just does not keep it. Same for the verdict returns (Option<T>, bool, the
// cache-mutator uint64_t): the reason for a refusal is already in the sink.

#include <Zahlen/COM/Types.hpp>
#include <Zahlen/COM/AssetTypes.hpp>
#include <Zahlen/Render/EnvironmentImage.hpp>
#include <Zahlen/Core/AssetID.hpp>
#include <Zahlen/Core/COM/ArrayView.hpp>
#include <Zahlen/Core/COM/Chain.hpp>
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
concept VisualSpawnSlice =
    std::same_as<std::remove_cvref_t<T>, Physics::Pose> ||
    std::same_as<std::remove_cvref_t<T>, ColorOverride> ||
    std::same_as<std::remove_cvref_t<T>, RoughnessOverride> ||
    std::same_as<std::remove_cvref_t<T>, MetallicOverride> ||
    std::same_as<std::remove_cvref_t<T>, DrawFlags> ||
    std::same_as<std::remove_cvref_t<T>, ZHLN::MaterialID> ||
    std::same_as<std::remove_cvref_t<T>, MaterialConfig>;

template <typename T>
concept StaticSpawnSlice =
    VisualSpawnSlice<T> || Physics::StaticBodyModifier<T>;

template <typename T>
concept KinematicSpawnSlice =
    VisualSpawnSlice<T> || Physics::RigidBodyModifier<T>;

template <typename T>
concept DynamicSpawnSlice =
    VisualSpawnSlice<T> ||
    std::same_as<std::remove_cvref_t<T>, Physics::DynamicMotion> ||
    Physics::RigidBodyModifier<T>;

template <typename T>
concept PrefabVisualSlice =
    VisualSpawnSlice<T> ||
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

template <typename T>
concept DynamicPrimitiveShape =
    std::same_as<std::remove_cvref_t<T>, BoxMeshDesc> ||
    std::same_as<std::remove_cvref_t<T>, SphereMeshDesc> ||
    std::same_as<std::remove_cvref_t<T>, CylinderMeshDesc> ||
    std::same_as<std::remove_cvref_t<T>, ConeMeshDesc> ||
    std::same_as<std::remove_cvref_t<T>, Physics::Box> ||
    std::same_as<std::remove_cvref_t<T>, Physics::Sphere> ||
    std::same_as<std::remove_cvref_t<T>, Physics::Cylinder>;

template <typename T>
concept StaticPrimitiveShape =
    DynamicPrimitiveShape<T> ||
    std::same_as<std::remove_cvref_t<T>, PlaneMeshDesc>;

template <typename T>
concept VisualPrimitiveShape = StaticPrimitiveShape<T>;

namespace TemplatedDetail {

template <VisualPrimitiveShape Shape>
[[nodiscard]] constexpr auto NormalizePrimitiveShape(const Shape& s) noexcept {
    using Raw = std::remove_cvref_t<Shape>;
    if constexpr (std::same_as<Raw, Physics::Box>) {
        return BoxMeshDesc {.halfExtents = s.halfExtents};
    } else if constexpr (std::same_as<Raw, Physics::Sphere>) {
        return SphereMeshDesc {.radius = s.radius};
    } else if constexpr (std::same_as<Raw, Physics::Cylinder>) {
        return CylinderMeshDesc {.radius = s.radius, .height = s.halfHeight * 2.0f};
    } else {
        return s;
    }
}

} // namespace TemplatedDetail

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
    virtual IPrefabRig* ReadPrefabRigRaw(uint64_t hash) const noexcept = 0;

    // A refcounted view over the prefab's cached virtual path bytes, or null
    // when nothing is cached under `hash`.
    virtual IArrayView<char>* PrefabVirtualPathRaw(uint64_t hash) const noexcept = 0;

    // Spawns the cached prefab in the chosen physics role and returns a
    // refcounted view of the entities it created (root first, followed by part
    // and light entities). PrefabSpawnFlags::None (= 0) is the default when no
    // PrefabSpawnFlags slice is passed: Animate, EmissiveVirtualLights, and
    // BoxColliders are opt-in, while InstantiateDynamicRaw always enables box
    // colliders regardless of flags.
    // - InstantiateRaw:          visual-only (no physics bodies created).
    // - InstantiateStaticRaw:    authored static colliders (or part OBBs when
    //                            PrefabSpawnFlags::BoxColliders is set).
    // - InstantiateDynamicRaw:   dynamic rigid bodies (part OBBs always on).
    // - InstantiateKinematicRaw: kinematic rigid bodies.
    // Null view when the prefab is not cached or the spawn chain is rejected.
    virtual IArrayView<Entity>* InstantiateRaw(
        uint64_t hash, const ChainInNode* spawnChain) noexcept = 0;
    virtual IArrayView<Entity>* InstantiateStaticRaw(
        uint64_t hash, const ChainInNode* spawnChain) noexcept = 0;
    virtual IArrayView<Entity>* InstantiateDynamicRaw(
        uint64_t hash, const ChainInNode* spawnChain) noexcept = 0;
    virtual IArrayView<Entity>* InstantiateKinematicRaw(
        uint64_t hash, const ChainInNode* spawnChain) noexcept = 0;

    // Spawns a procedural primitive entity (mesh, material, transforms, and
    // role-typed body component when physical). Its procedural mesh and default
    // material are cached by deterministic AssetID in the asset library and
    // automatically rebuilt across device resets.
    // An invalid Entity / a Spawned<T> that tests false when the primitive
    // could not be built (bad chain, unsupported shape, body creation failed).
    virtual Entity SpawnVisualRaw(
        const ChainInNode* primitiveChain, bool buildBLAS) noexcept = 0;
    virtual Spawned<Physics::StaticBodyID> SpawnStaticRaw(
        const ChainInNode* primitiveChain, bool buildBLAS) noexcept = 0;
    virtual Spawned<Physics::DynamicBodyID> SpawnDynamicRaw(
        const ChainInNode* primitiveChain, bool buildBLAS) noexcept = 0;
    virtual Spawned<Physics::KinematicBodyID> SpawnKinematicRaw(
        const ChainInNode* primitiveChain, bool buildBLAS) noexcept = 0;

    virtual Option<EnvironmentImageInfo> FindEnvironmentImage(StringView key) const noexcept = 0;

    // Borrowed linear RGBA floats owned by the cache: valid until the cache is
    // cleared or the engine is destroyed. Empty when the key is unknown.
    virtual Span<const float> EnvironmentPixels(StringView key) const noexcept = 0;

    virtual void ClearCache() noexcept = 0;
    // False when the chain is malformed or the cache refused the mesh.
    virtual bool CacheCollisionMesh(const ChainInNode* chain) noexcept = 0;
    // Borrowed collision spans remain valid until cache replacement/clear or
    // destruction; never retain them across those operations.
    virtual Option<CollisionMeshInfo> GetCollisionMesh(CollisionAssetID id) const noexcept = 0;
    virtual bool CacheEnvironmentImage(const ChainInNode* chain) noexcept = 0;
    virtual Option<EnvironmentImageCacheInfo> GetEnvironmentImage(StringView key) const noexcept = 0;
    // Copies flat data. Cached prefab GPU resources become cache-owned.
    // Do not destroy transferred mesh resources independently after success.
    // Zero when the chain did not describe a registrable prefab.
    virtual uint64_t RegisterPrefab(const ChainInNode* chain) noexcept = 0;

    // Validates every part before replacing aliases/retiring old buffers.
    // CPU nodes, colliders, animations and prefab address remain unchanged.
    // Live morph offsets/scratch buffers are rebound; animated weights and
    // joint palette offsets are retained. Returns the new monotonic revision,
    // or zero when validation rejected the prefab.
    virtual uint64_t ReplacePrefabGPUResources(const ChainInNode* chain) noexcept = 0;

    // --- Ergonomics: compiled in the consumer's TU, never in the library ---

    auto MaterialHash(StringView name) const noexcept -> MaterialID {
        return MaterialID {AssetHash(name).raw};
    }

    auto CollisionAssetHash(StringView name) const noexcept -> CollisionAssetID {
        return CollisionAssetID {AssetHash(name).raw};
    }

    // Cache conveniences, not file seams: both work from a hash the caller
    // already has, or from a path string that is only ever hashed -- neither
    // opens anything.
    // An empty Ref when the prefab is not cached.
    auto ReadPrefabRig(uint64_t hash) const noexcept -> Ref<IPrefabRig> {
        return Ref<IPrefabRig>::Adopt(ReadPrefabRigRaw(hash));
    }

    // The cache key, or zero when nothing is cached under that path.
    auto FindPrefab(StringView virtualPath) const noexcept -> uint64_t {
        const uint64_t hash = PrefabHash(virtualPath);
        return HasPrefab(hash) ? hash : 0;
    }

    // Empty when nothing is cached under `hash`.
    auto PrefabVirtualPath(uint64_t hash) const -> std::string {
        return CollectStringView(PrefabVirtualPathRaw(hash));
    }

    template <PrefabVisualSlice... Slices>
    auto Instantiate(uint64_t hash, const Slices&... slices) -> std::vector<Entity> {
        const auto chain = InChain(slices...);
        return CollectArrayView<Entity>(InstantiateRaw(hash, chain));
    }

    template <PrefabStaticSlice... Slices>
        requires (!((std::same_as<std::remove_cvref_t<Slices>, Physics::SurfaceMaterial> || ...) &&
                    (std::same_as<std::remove_cvref_t<Slices>, Physics::PhysicsMaterialID> || ...)))
    auto InstantiateStatic(uint64_t hash, const Slices&... slices) -> std::vector<Entity> {
        const auto chain = InChain(slices...);
        return CollectArrayView<Entity>(InstantiateStaticRaw(hash, chain));
    }

    template <PrefabDynamicSlice... Slices>
        requires (!((std::same_as<std::remove_cvref_t<Slices>, Physics::SurfaceMaterial> || ...) &&
                    (std::same_as<std::remove_cvref_t<Slices>, Physics::PhysicsMaterialID> || ...)))
    auto InstantiateDynamic(uint64_t hash, const Slices&... slices) -> std::vector<Entity> {
        const auto chain = InChain(slices...);
        return CollectArrayView<Entity>(InstantiateDynamicRaw(hash, chain));
    }

    template <PrefabKinematicSlice... Slices>
        requires (!((std::same_as<std::remove_cvref_t<Slices>, Physics::SurfaceMaterial> || ...) &&
                    (std::same_as<std::remove_cvref_t<Slices>, Physics::PhysicsMaterialID> || ...)))
    auto InstantiateKinematic(uint64_t hash, const Slices&... slices) -> std::vector<Entity> {
        const auto chain = InChain(slices...);
        return CollectArrayView<Entity>(InstantiateKinematicRaw(hash, chain));
    }

    template <VisualPrimitiveShape Shape, VisualSpawnSlice... Slices>
    auto SpawnVisual(const Shape& shape, const Slices&... slices) noexcept -> Entity {
        const auto desc = TemplatedDetail::NormalizePrimitiveShape(shape);
        return SpawnVisualRaw(InChain(desc, slices...), true);
    }

    template <StaticPrimitiveShape Shape, StaticSpawnSlice... Slices>
        requires (!((std::same_as<std::remove_cvref_t<Slices>, Physics::SurfaceMaterial> || ...) &&
                    (std::same_as<std::remove_cvref_t<Slices>, Physics::PhysicsMaterialID> || ...)))
    auto SpawnStatic(const Shape& shape, const Slices&... slices) noexcept
        -> Spawned<Physics::StaticBodyID> {
        const auto desc = TemplatedDetail::NormalizePrimitiveShape(shape);
        return SpawnStaticRaw(InChain(desc, slices...), true);
    }

    template <DynamicPrimitiveShape Shape, DynamicSpawnSlice... Slices>
        requires (!((std::same_as<std::remove_cvref_t<Slices>, Physics::SurfaceMaterial> || ...) &&
                    (std::same_as<std::remove_cvref_t<Slices>, Physics::PhysicsMaterialID> || ...)))
    auto SpawnDynamic(const Shape& shape, const Slices&... slices) noexcept
        -> Spawned<Physics::DynamicBodyID> {
        const auto desc = TemplatedDetail::NormalizePrimitiveShape(shape);
        return SpawnDynamicRaw(InChain(desc, slices...), true);
    }

    template <DynamicPrimitiveShape Shape, KinematicSpawnSlice... Slices>
        requires (!((std::same_as<std::remove_cvref_t<Slices>, Physics::SurfaceMaterial> || ...) &&
                    (std::same_as<std::remove_cvref_t<Slices>, Physics::PhysicsMaterialID> || ...)))
    auto SpawnKinematic(const Shape& shape, const Slices&... slices) noexcept
        -> Spawned<Physics::KinematicBodyID> {
        const auto desc = TemplatedDetail::NormalizePrimitiveShape(shape);
        return SpawnKinematicRaw(InChain(desc, slices...), true);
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

} // namespace ZHLN::COM
