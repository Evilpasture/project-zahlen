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

#include <Zahlen/COM/IAssetFileProvider.hpp>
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
#include <expected>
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
    std::same_as<std::remove_cvref_t<T>, SpawnVisualOverride> ||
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

// Optional COM::InChain payload for IAssetLibrary::MountDirectoryRaw.
struct MountDirectoryOptions {
    StringView virtualPrefix   = {};
    bool       caseInsensitive = false;
};

static_assert(std::is_standard_layout_v<MountDirectoryOptions> &&
              std::is_trivially_copyable_v<MountDirectoryOptions>);

// Refcounted read-only virtual file view returned by IAssetLibrary::OpenVirtualFile.
// Uncompressed .pak entries pin the underlying mapped archive for zero-copy reads.
struct IVirtualFile : IObject {
    [[nodiscard]] virtual Span<const std::byte> Bytes() const noexcept = 0;
    [[nodiscard]] virtual bool                  IsZeroCopy() const noexcept = 0;

    [[nodiscard]] auto Text() const noexcept -> std::string_view {
        const auto bytes = Bytes();
        return {reinterpret_cast<const char*>(bytes.data), bytes.size};
    }

  protected:
    ~IVirtualFile() = default;
};

static_assert(AuditInterfaceABI<IVirtualFile>(), "IVirtualFile violates the COM ABI rules.");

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
    [[nodiscard]] virtual AssetID AssetHash(StringView name) const noexcept = 0;

    // The cache key for a virtual path. Pure function of the string, so a
    // caller can compute it once and keep it.
    [[nodiscard]] virtual uint64_t PrefabHash(StringView virtualPath) const noexcept = 0;

    [[nodiscard]] virtual bool HasPrefab(uint64_t hash) const noexcept = 0;

    [[nodiscard]] virtual Option<PrefabInfo> DescribePrefab(uint64_t hash) const noexcept = 0;

    [[nodiscard]] virtual Result<PrefabBoundsInfo> GetPrefabBounds(uint64_t hash) const noexcept = 0;
    [[nodiscard]] virtual Option<uint64_t>         PrefabRevision(uint64_t hash) const noexcept = 0;
    [[nodiscard]] virtual Result<IPrefabRig*>      ReadPrefabRigRaw(uint64_t hash) const noexcept = 0;

    // Returns a refcounted view over the prefab's cached virtual path bytes
    // (or Error::AssetNotCached when nothing is cached under `hash`).
    [[nodiscard]] virtual Result<IArrayView<char>*> PrefabVirtualPathRaw(uint64_t hash) const noexcept = 0;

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
    [[nodiscard]] virtual Result<IArrayView<Entity>*> InstantiateRaw(
        uint64_t hash, const ChainInNode* spawnChain) noexcept = 0;
    [[nodiscard]] virtual Result<IArrayView<Entity>*> InstantiateStaticRaw(
        uint64_t hash, const ChainInNode* spawnChain) noexcept = 0;
    [[nodiscard]] virtual Result<IArrayView<Entity>*> InstantiateDynamicRaw(
        uint64_t hash, const ChainInNode* spawnChain) noexcept = 0;
    [[nodiscard]] virtual Result<IArrayView<Entity>*> InstantiateKinematicRaw(
        uint64_t hash, const ChainInNode* spawnChain) noexcept = 0;

    // Spawns a procedural primitive entity (mesh, material, transforms, and
    // role-typed body component when physical). Its procedural mesh and default
    // material are cached by deterministic AssetID in the asset library and
    // automatically rebuilt across device resets.
    [[nodiscard]] virtual Result<Entity> SpawnVisualRaw(
        const ChainInNode* primitiveChain, bool buildBLAS) noexcept = 0;
    [[nodiscard]] virtual Result<Spawned<Physics::StaticBodyID>> SpawnStaticRaw(
        const ChainInNode* primitiveChain, bool buildBLAS) noexcept = 0;
    [[nodiscard]] virtual Result<Spawned<Physics::DynamicBodyID>> SpawnDynamicRaw(
        const ChainInNode* primitiveChain, bool buildBLAS) noexcept = 0;
    [[nodiscard]] virtual Result<Spawned<Physics::KinematicBodyID>> SpawnKinematicRaw(
        const ChainInNode* primitiveChain, bool buildBLAS) noexcept = 0;

    [[nodiscard]] virtual Option<EnvironmentImageInfo> FindEnvironmentImage(StringView key) const noexcept = 0;

    // Borrowed linear RGBA floats owned by the cache: valid until the cache is
    // cleared or the engine is destroyed. Empty when the key is unknown.
    [[nodiscard]] virtual Span<const float> EnvironmentPixels(StringView key) const noexcept = 0;

    virtual Result<void> MountDirectoryRaw(StringView path, const ChainInNode* options) noexcept = 0;
    virtual Result<void> UnmountDirectory(StringView path) noexcept = 0;
    virtual Result<void> MountPak(StringView path) noexcept = 0;
    [[nodiscard]] virtual bool VirtualFileExists(StringView path) const noexcept = 0;
    [[nodiscard]] virtual Result<uint64_t> VirtualFileSize(StringView path) const noexcept = 0;
    [[nodiscard]] virtual Result<IVirtualFile*> OpenVirtualFileRaw(StringView path) const noexcept = 0;
    // Resolves and opens/maps `path` once and invokes `onBytes` with a borrowed
    // read-only view (zero-copy for uncompressed .pak entries).
    [[nodiscard]] virtual Result<void> VisitVirtualFileRaw(
        StringView path,
        void*      userData,
        void     (*onBytes)(void* userData, Span<const std::byte> bytes) noexcept
    ) const noexcept = 0;

    // Installs the host's asset file provider, taking its own reference. Until
    // one is installed every file-backed request fails with
    // AssetFileError::ProviderMissing; install it before loading assets.
    virtual Result<void> SetFileProviderRaw(IAssetFileProvider* provider) noexcept = 0;

    // Convenience for `SetFileProvider(MakeHostAssetFileProvider())`: the engine
    // keeps its own reference, so the caller's may go away.
    [[nodiscard]] auto SetFileProvider(const Ref<IAssetFileProvider>& provider) noexcept -> Result<void> {
        return SetFileProviderRaw(provider.Get());
    }
    virtual void ClearCache() noexcept = 0;
    virtual Result<void> CacheCollisionMesh(const ChainInNode* chain) noexcept = 0;
    // Borrowed collision spans remain valid until cache replacement/clear or
    // destruction; never retain them across those operations.
    [[nodiscard]] virtual Result<CollisionMeshInfo> GetCollisionMesh(CollisionAssetID id) const noexcept = 0;
    virtual Result<void> CacheEnvironmentImage(const ChainInNode* chain) noexcept = 0;
    [[nodiscard]] virtual Result<EnvironmentImageCacheInfo> GetEnvironmentImage(StringView key) const noexcept = 0;
    // Copies flat data. Cached prefab GPU resources become cache-owned.
    // Do not destroy transferred mesh resources independently after success.
    virtual Result<uint64_t> RegisterPrefab(const ChainInNode* chain) noexcept = 0;

    // Validates every part before replacing aliases/retiring old buffers.
    // CPU nodes, colliders, animations and prefab address remain unchanged.
    // Live morph offsets/scratch buffers are rebound; animated weights and
    // joint palette offsets are retained. Returns the new monotonic revision.
    virtual Result<uint64_t> ReplacePrefabGPUResources(const ChainInNode* chain) noexcept = 0;

    // Format importer registration and high-level prefab loading. Format
    // plugins (such as glTF and BSP) register themselves in OnStart and
    // unregister in OnStop so callers can load and instantiate virtual paths
    // without linking format-specific libraries directly.
    virtual Result<void> RegisterImporter(IAssetImporter* importer) noexcept = 0;
    virtual bool         UnregisterImporter(IAssetImporter* importer) noexcept = 0;
    [[nodiscard]] virtual bool HasImporter(StringView formatOrPath) const noexcept = 0;
    [[nodiscard]] virtual Result<uint64_t> LoadPrefabRaw(
        StringView virtualPath, StringView formatOverride, const ChainInNode* options) noexcept = 0;
    [[nodiscard]] virtual Result<uint64_t> LoadPrefabFromBytesRaw(
        Span<const std::byte> bytes, StringView virtualPath, StringView formatOverride,
        const ChainInNode* options) noexcept = 0;

    // --- Ergonomics: compiled in the consumer's TU, never in the library ---

    [[nodiscard]] auto MaterialHash(StringView name) const noexcept -> MaterialID {
        return MaterialID {AssetHash(name).raw};
    }

    [[nodiscard]] auto CollisionAssetHash(StringView name) const noexcept -> CollisionAssetID {
        return CollisionAssetID {AssetHash(name).raw};
    }

    auto MountDirectory(StringView path) noexcept -> Result<void> {
        return MountDirectoryRaw(path, nullptr);
    }

    auto MountDirectory(StringView path, const MountDirectoryOptions& options) noexcept -> Result<void> {
        return MountDirectoryRaw(path, InChain(options));
    }

    [[nodiscard]] auto OpenVirtualFile(StringView path) const noexcept -> std::expected<Ref<IVirtualFile>, ErrorCode> {
        const Result<IVirtualFile*> opened = OpenVirtualFileRaw(path);
        if (!opened.HasValue()) return std::unexpected(opened.error);
        return Ref<IVirtualFile>::Adopt(opened.value);
    }

    [[nodiscard]] auto ReadPrefabRig(uint64_t hash) const noexcept -> std::expected<Ref<IPrefabRig>, ErrorCode> {
        const Result<IPrefabRig*> rig = ReadPrefabRigRaw(hash);
        if (!rig.HasValue()) return std::unexpected(rig.error);
        if (rig.value == nullptr) return std::unexpected(Error::NullArgument);
        return Ref<IPrefabRig>::Adopt(rig.value);
    }

    template <typename Fn>
    auto WithVirtualBytes(StringView path, Fn&& fn) const noexcept -> Result<void> {
        using FnType = std::remove_reference_t<Fn>;
        FnType* ptr  = &fn;
        return VisitVirtualFileRaw(
            path,
            const_cast<void*>(static_cast<const void*>(ptr)),
            +[](void* userData, Span<const std::byte> bytes) noexcept {
                (*static_cast<FnType*>(userData))(std::span<const std::byte>(bytes.data, bytes.size));
            }
        );
    }

    [[nodiscard]] auto ReadVirtualBytes(StringView path, uint64_t maxBytes = (256ULL << 20)) const
        -> std::expected<std::vector<std::byte>, ErrorCode> {
        const Result<uint64_t> sz = VirtualFileSize(path);
        if (!sz.HasValue()) return std::unexpected(sz.error);
        if (sz.value > maxBytes) return std::unexpected(Error::InvalidArgument);
        auto opened = OpenVirtualFile(path);
        if (!opened) return std::unexpected(opened.error());
        const Span<const std::byte> bytes = (*opened)->Bytes();
        return std::vector<std::byte>(bytes.data, bytes.data + bytes.size);
    }

    [[nodiscard]] auto ReadVirtualText(StringView path, uint64_t maxBytes = (16ULL << 20)) const
        -> std::expected<std::string, ErrorCode> {
        const Result<uint64_t> sz = VirtualFileSize(path);
        if (!sz.HasValue()) return std::unexpected(sz.error);
        if (sz.value > maxBytes) return std::unexpected(Error::InvalidArgument);
        auto opened = OpenVirtualFile(path);
        if (!opened) return std::unexpected(opened.error());
        return std::string((*opened)->Text());
    }

    auto FindPrefab(StringView virtualPath) const noexcept -> Result<uint64_t> {
        const uint64_t hash = PrefabHash(virtualPath);
        if (!HasPrefab(hash)) return Error::AssetNotCached;
        return hash;
    }

    auto LoadPrefab(StringView virtualPath) noexcept -> Result<uint64_t> {
        return LoadPrefabRaw(virtualPath, {}, nullptr);
    }

    template <ChainPayload... OptionTs>
        requires (sizeof...(OptionTs) > 0)
    auto LoadPrefab(StringView virtualPath, const OptionTs&... options) noexcept -> Result<uint64_t> {
        return LoadPrefabRaw(virtualPath, {}, InChain(options...));
    }

    auto LoadPrefabAs(StringView virtualPath, StringView formatOverride) noexcept -> Result<uint64_t> {
        return LoadPrefabRaw(virtualPath, formatOverride, nullptr);
    }

    template <ChainPayload... OptionTs>
        requires (sizeof...(OptionTs) > 0)
    auto LoadPrefabAs(StringView virtualPath, StringView formatOverride, const OptionTs&... options) noexcept
        -> Result<uint64_t> {
        return LoadPrefabRaw(virtualPath, formatOverride, InChain(options...));
    }

    auto LoadPrefabFromBytes(Span<const std::byte> bytes, StringView virtualPath) noexcept -> Result<uint64_t> {
        return LoadPrefabFromBytesRaw(bytes, virtualPath, {}, nullptr);
    }

    template <ChainPayload... OptionTs>
        requires (sizeof...(OptionTs) > 0)
    auto LoadPrefabFromBytes(Span<const std::byte> bytes, StringView virtualPath,
                             const OptionTs&... options) noexcept -> Result<uint64_t> {
        return LoadPrefabFromBytesRaw(bytes, virtualPath, {}, InChain(options...));
    }

    auto LoadPrefabFromBytesAs(Span<const std::byte> bytes, StringView virtualPath,
                               StringView formatOverride) noexcept -> Result<uint64_t> {
        return LoadPrefabFromBytesRaw(bytes, virtualPath, formatOverride, nullptr);
    }

    template <ChainPayload... OptionTs>
        requires (sizeof...(OptionTs) > 0)
    auto LoadPrefabFromBytesAs(Span<const std::byte> bytes, StringView virtualPath, StringView formatOverride,
                               const OptionTs&... options) noexcept -> Result<uint64_t> {
        return LoadPrefabFromBytesRaw(bytes, virtualPath, formatOverride, InChain(options...));
    }

    [[nodiscard]] auto PrefabVirtualPath(uint64_t hash) const -> std::expected<std::string, ErrorCode> {
        return CollectStringView(PrefabVirtualPathRaw(hash));
    }

    template <PrefabVisualSlice... Slices>
    [[nodiscard]] auto Instantiate(uint64_t hash, const Slices&... slices) -> std::expected<std::vector<Entity>, ErrorCode> {
        const auto chain = InChain(slices...);
        return CollectArrayView<Entity>(InstantiateRaw(hash, chain));
    }

    template <PrefabVisualSlice... Slices>
    [[nodiscard]] auto Instantiate(StringView virtualPath, const Slices&... slices)
        -> std::expected<std::vector<Entity>, ErrorCode> {
        const Result<uint64_t> loaded = LoadPrefab(virtualPath);
        if (!loaded.HasValue()) return std::unexpected(loaded.error);
        return Instantiate(loaded.value, slices...);
    }

    template <PrefabStaticSlice... Slices>
        requires (!((std::same_as<std::remove_cvref_t<Slices>, Physics::SurfaceMaterial> || ...) &&
                    (std::same_as<std::remove_cvref_t<Slices>, Physics::PhysicsMaterialID> || ...)))
    [[nodiscard]] auto InstantiateStatic(uint64_t hash, const Slices&... slices)
        -> std::expected<std::vector<Entity>, ErrorCode> {
        const auto chain = InChain(slices...);
        return CollectArrayView<Entity>(InstantiateStaticRaw(hash, chain));
    }

    template <PrefabStaticSlice... Slices>
        requires (!((std::same_as<std::remove_cvref_t<Slices>, Physics::SurfaceMaterial> || ...) &&
                    (std::same_as<std::remove_cvref_t<Slices>, Physics::PhysicsMaterialID> || ...)))
    [[nodiscard]] auto InstantiateStatic(StringView virtualPath, const Slices&... slices)
        -> std::expected<std::vector<Entity>, ErrorCode> {
        const Result<uint64_t> loaded = LoadPrefab(virtualPath);
        if (!loaded.HasValue()) return std::unexpected(loaded.error);
        return InstantiateStatic(loaded.value, slices...);
    }

    template <PrefabDynamicSlice... Slices>
        requires (!((std::same_as<std::remove_cvref_t<Slices>, Physics::SurfaceMaterial> || ...) &&
                    (std::same_as<std::remove_cvref_t<Slices>, Physics::PhysicsMaterialID> || ...)))
    [[nodiscard]] auto InstantiateDynamic(uint64_t hash, const Slices&... slices)
        -> std::expected<std::vector<Entity>, ErrorCode> {
        const auto chain = InChain(slices...);
        return CollectArrayView<Entity>(InstantiateDynamicRaw(hash, chain));
    }

    template <PrefabDynamicSlice... Slices>
        requires (!((std::same_as<std::remove_cvref_t<Slices>, Physics::SurfaceMaterial> || ...) &&
                    (std::same_as<std::remove_cvref_t<Slices>, Physics::PhysicsMaterialID> || ...)))
    [[nodiscard]] auto InstantiateDynamic(StringView virtualPath, const Slices&... slices)
        -> std::expected<std::vector<Entity>, ErrorCode> {
        const Result<uint64_t> loaded = LoadPrefab(virtualPath);
        if (!loaded.HasValue()) return std::unexpected(loaded.error);
        return InstantiateDynamic(loaded.value, slices...);
    }

    template <PrefabKinematicSlice... Slices>
        requires (!((std::same_as<std::remove_cvref_t<Slices>, Physics::SurfaceMaterial> || ...) &&
                    (std::same_as<std::remove_cvref_t<Slices>, Physics::PhysicsMaterialID> || ...)))
    [[nodiscard]] auto InstantiateKinematic(uint64_t hash, const Slices&... slices)
        -> std::expected<std::vector<Entity>, ErrorCode> {
        const auto chain = InChain(slices...);
        return CollectArrayView<Entity>(InstantiateKinematicRaw(hash, chain));
    }

    template <PrefabKinematicSlice... Slices>
        requires (!((std::same_as<std::remove_cvref_t<Slices>, Physics::SurfaceMaterial> || ...) &&
                    (std::same_as<std::remove_cvref_t<Slices>, Physics::PhysicsMaterialID> || ...)))
    [[nodiscard]] auto InstantiateKinematic(StringView virtualPath, const Slices&... slices)
        -> std::expected<std::vector<Entity>, ErrorCode> {
        const Result<uint64_t> loaded = LoadPrefab(virtualPath);
        if (!loaded.HasValue()) return std::unexpected(loaded.error);
        return InstantiateKinematic(loaded.value, slices...);
    }

    template <VisualPrimitiveShape Shape, VisualSpawnSlice... Slices>
    [[nodiscard]] auto SpawnVisual(const Shape& shape, const Slices&... slices) noexcept -> Result<Entity> {
        const auto desc = TemplatedDetail::NormalizePrimitiveShape(shape);
        return SpawnVisualRaw(InChain(desc, slices...), true);
    }

    template <StaticPrimitiveShape Shape, StaticSpawnSlice... Slices>
        requires (!((std::same_as<std::remove_cvref_t<Slices>, Physics::SurfaceMaterial> || ...) &&
                    (std::same_as<std::remove_cvref_t<Slices>, Physics::PhysicsMaterialID> || ...)))
    [[nodiscard]] auto SpawnStatic(const Shape& shape, const Slices&... slices) noexcept
        -> Result<Spawned<Physics::StaticBodyID>> {
        const auto desc = TemplatedDetail::NormalizePrimitiveShape(shape);
        return SpawnStaticRaw(InChain(desc, slices...), true);
    }

    template <DynamicPrimitiveShape Shape, DynamicSpawnSlice... Slices>
        requires (!((std::same_as<std::remove_cvref_t<Slices>, Physics::SurfaceMaterial> || ...) &&
                    (std::same_as<std::remove_cvref_t<Slices>, Physics::PhysicsMaterialID> || ...)))
    [[nodiscard]] auto SpawnDynamic(const Shape& shape, const Slices&... slices) noexcept
        -> Result<Spawned<Physics::DynamicBodyID>> {
        const auto desc = TemplatedDetail::NormalizePrimitiveShape(shape);
        return SpawnDynamicRaw(InChain(desc, slices...), true);
    }

    template <DynamicPrimitiveShape Shape, KinematicSpawnSlice... Slices>
        requires (!((std::same_as<std::remove_cvref_t<Slices>, Physics::SurfaceMaterial> || ...) &&
                    (std::same_as<std::remove_cvref_t<Slices>, Physics::PhysicsMaterialID> || ...)))
    [[nodiscard]] auto SpawnKinematic(const Shape& shape, const Slices&... slices) noexcept
        -> Result<Spawned<Physics::KinematicBodyID>> {
        const auto desc = TemplatedDetail::NormalizePrimitiveShape(shape);
        return SpawnKinematicRaw(InChain(desc, slices...), true);
    }

    auto CacheEnvironmentImage(StringView key, const EnvironmentImage& img) noexcept -> Result<void> {
        return CacheEnvironmentImage(InChain(EnvironmentImageCacheInfo {
            .key          = key,
            .extent       = {.width = img.width, .height = img.height},
            .rgba         = Span<const float>(img.rgba.data(), img.rgba.size()),
            .lightingRgba = Span<const float>(img.lightingRgba.data(), img.lightingRgba.size()),
            .sun          = img.sun ? Option<EnvironmentSun>(*img.sun) : Option<EnvironmentSun>{},
            .contentHash  = img.contentHash,
        }));
    }

protected:
    ~IAssetLibrary() = default;
};

static_assert(AuditInterfaceABI<IAssetLibrary>(), "IAssetLibrary violates the COM ABI rules.");

} // namespace ZHLN::COM
