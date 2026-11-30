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
concept SpawnSlice =
    std::same_as<std::remove_cvref_t<T>, SpawnPose> ||
    std::same_as<std::remove_cvref_t<T>, SpawnPhysicsDesc> ||
    std::same_as<std::remove_cvref_t<T>, SpawnVisualOverride> ||
    std::same_as<std::remove_cvref_t<T>, SpawnAnimationDesc> ||
    std::same_as<std::remove_cvref_t<T>, SpawnLightingDesc> ||
    std::same_as<std::remove_cvref_t<T>, ZHLN::MaterialID> ||
    std::same_as<std::remove_cvref_t<T>, MaterialConfig> ||
    std::same_as<std::remove_cvref_t<T>, ZHLN::Physics::Sensor> ||
    std::same_as<std::remove_cvref_t<T>, ZHLN::Physics::CollisionFilter>;

template <typename T>
concept PrimitiveSpawnSlice =
    SpawnSlice<T> || std::same_as<std::remove_cvref_t<T>, MeshBuildOptions>;

// Optional COM::InChain payload for IAssetLibrary::MountDirectoryRaw.
struct MountDirectoryOptions {
    StringView virtualPrefix   = {};
    bool       caseInsensitive = false;
};

static_assert(std::is_standard_layout_v<MountDirectoryOptions> &&
              std::is_trivially_copyable_v<MountDirectoryOptions>);

// Optional COM::InChain payload for LoadPrefab / LoadPrefabFromBytes overriding
// extension-based importer selection (e.g. "gltf", "bsp"). Stripped before the
// remaining options chain is forwarded to the matched IAssetImporter.
struct ImporterFormatDesc {
    StringView format = {};
};

static_assert(std::is_standard_layout_v<ImporterFormatDesc> &&
              std::is_trivially_copyable_v<ImporterFormatDesc>);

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

    // Spawns the cached prefab and returns a refcounted view of the entities
    // it created (root first, followed by part and light entities).
    // `spawnChain` accepts nullptr (defaults) or any combination of orthogonal
    // spawn slices (SpawnPose, SpawnPhysicsDesc, SpawnVisualOverride,
    // SpawnAnimationDesc, SpawnLightingDesc, ZHLN::MaterialID, MaterialConfig,
    // ZHLN::Physics::Sensor, ZHLN::Physics::CollisionFilter) via COM::InChain.
    [[nodiscard]] virtual Result<IArrayView<Entity>*> InstantiateRaw(uint64_t hash,
                                                                     const ChainInNode* spawnChain) noexcept = 0;

    // Spawns a procedural primitive entity (mesh, material, transforms, and
    // optional role-typed body component). Its procedural mesh and default
    // material are cached by deterministic AssetID in the asset library and
    // automatically rebuilt across device resets. Accepts exactly one shape
    // node (BoxMeshDesc, PlaneMeshDesc, SphereMeshDesc, CylinderMeshDesc, or
    // ConeMeshDesc) plus optional spawn slices and optional MeshBuildOptions.
    virtual Result<Entity> SpawnPrimitive(const ChainInNode* primitiveChain) noexcept = 0;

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
    [[nodiscard]] virtual Result<uint64_t> LoadPrefabRaw(StringView virtualPath, const ChainInNode* options) noexcept = 0;
    [[nodiscard]] virtual Result<uint64_t> LoadPrefabFromBytesRaw(Span<const std::byte> bytes, StringView virtualPath,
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
        return LoadPrefabRaw(virtualPath, nullptr);
    }

    template <ChainPayload... OptionTs>
        requires (sizeof...(OptionTs) > 0)
    auto LoadPrefab(StringView virtualPath, const OptionTs&... options) noexcept -> Result<uint64_t> {
        return LoadPrefabRaw(virtualPath, InChain(options...));
    }

    auto LoadPrefabFromBytes(Span<const std::byte> bytes, StringView virtualPath) noexcept -> Result<uint64_t> {
        return LoadPrefabFromBytesRaw(bytes, virtualPath, nullptr);
    }

    template <ChainPayload... OptionTs>
        requires (sizeof...(OptionTs) > 0)
    auto LoadPrefabFromBytes(Span<const std::byte> bytes, StringView virtualPath,
                             const OptionTs&... options) noexcept -> Result<uint64_t> {
        return LoadPrefabFromBytesRaw(bytes, virtualPath, InChain(options...));
    }

    [[nodiscard]] auto PrefabVirtualPath(uint64_t hash) const -> std::expected<std::string, ErrorCode> {
        return CollectStringView(PrefabVirtualPathRaw(hash));
    }

    template <SpawnSlice... Slices>
    [[nodiscard]] auto Instantiate(uint64_t hash, const Slices&... slices) -> std::expected<std::vector<Entity>, ErrorCode> {
        const auto chain = InChain(slices...);
        return CollectArrayView<Entity>(InstantiateRaw(hash, chain));
    }

    template <SpawnSlice... Slices>
    [[nodiscard]] auto Instantiate(StringView virtualPath, const Slices&... slices)
        -> std::expected<std::vector<Entity>, ErrorCode> {
        const Result<uint64_t> loaded = LoadPrefab(virtualPath);
        if (!loaded.HasValue()) return std::unexpected(loaded.error);
        return Instantiate(loaded.value, slices...);
    }

    template <SpawnSlice... Slices>
    [[nodiscard]] auto SpawnPrefab(uint64_t hash, const Slices&... slices) noexcept -> Result<Entity> {
        const auto chain   = InChain(slices...);
        auto       adopted = AdoptArrayView<Entity>(InstantiateRaw(hash, chain));
        if (!adopted) return adopted.error();
        const Span<const Entity> items = (*adopted)->Items();
        if (items.empty()) return Error::InvalidArgument;
        return items[0];
    }

    template <SpawnSlice... Slices>
    [[nodiscard]] auto SpawnPrefab(StringView virtualPath, const Slices&... slices) noexcept -> Result<Entity> {
        const Result<uint64_t> loaded = LoadPrefab(virtualPath);
        if (!loaded.HasValue()) return loaded.error;
        return SpawnPrefab(loaded.value, slices...);
    }

    template <PrimitiveSpawnSlice... Slices>
    [[nodiscard]] auto TrySpawnBox(ZHLN::FVec3 halfExtents, const Slices&... slices) noexcept -> Result<Entity> {
        return SpawnPrimitive(
            InChain(BoxMeshDesc {.halfExtents = halfExtents, .color = {0.8F, 0.4F, 0.2F, -1.0F}}, slices...)
        );
    }

    template <PrimitiveSpawnSlice... Slices>
    auto SpawnBox(ZHLN::FVec3 halfExtents, const Slices&... slices) noexcept -> Entity {
        return TrySpawnBox(halfExtents, slices...).ValueOr(Entity {});
    }

    [[nodiscard]] auto TrySpawnPlane(float extent = 10.0F, ZHLN::FVec4 color = {0.6F, 0.6F, 0.6F, 1.0F}) noexcept
        -> Result<Entity> {
        return SpawnPrimitive(InChain(PlaneMeshDesc {.extent = extent, .color = color}));
    }

    template <PrimitiveSpawnSlice... Slices>
        requires (sizeof...(Slices) >= 1)
    [[nodiscard]] auto TrySpawnPlane(float extent, ZHLN::FVec4 color, const Slices&... slices) noexcept
        -> Result<Entity> {
        return SpawnPrimitive(InChain(PlaneMeshDesc {.extent = extent, .color = color}, slices...));
    }

    template <PrimitiveSpawnSlice... Slices>
        requires (sizeof...(Slices) >= 1)
    [[nodiscard]] auto TrySpawnPlane(float extent, const Slices&... slices) noexcept -> Result<Entity> {
        return TrySpawnPlane(extent, ZHLN::FVec4 {0.6F, 0.6F, 0.6F, 1.0F}, slices...);
    }

    auto SpawnPlane(float extent = 10.0F, ZHLN::FVec4 color = {0.6F, 0.6F, 0.6F, 1.0F}) noexcept -> Entity {
        return TrySpawnPlane(extent, color).ValueOr(Entity {});
    }

    template <PrimitiveSpawnSlice... Slices>
        requires (sizeof...(Slices) >= 1)
    auto SpawnPlane(float extent, ZHLN::FVec4 color, const Slices&... slices) noexcept -> Entity {
        return TrySpawnPlane(extent, color, slices...).ValueOr(Entity {});
    }

    template <PrimitiveSpawnSlice... Slices>
        requires (sizeof...(Slices) >= 1)
    auto SpawnPlane(float extent, const Slices&... slices) noexcept -> Entity {
        return TrySpawnPlane(extent, slices...).ValueOr(Entity {});
    }

    [[nodiscard]] auto TrySpawnSphere(float radius = 0.5F) noexcept -> Result<Entity> {
        return SpawnPrimitive(InChain(SphereMeshDesc {.radius = radius, .color = {0.8F, 0.4F, 0.2F, -1.0F}}));
    }

    template <PrimitiveSpawnSlice... Slices>
        requires (sizeof...(Slices) >= 1)
    [[nodiscard]] auto TrySpawnSphere(float radius, const Slices&... slices) noexcept -> Result<Entity> {
        return SpawnPrimitive(InChain(SphereMeshDesc {.radius = radius, .color = {0.8F, 0.4F, 0.2F, -1.0F}}, slices...));
    }

    auto SpawnSphere(float radius = 0.5F) noexcept -> Entity {
        return TrySpawnSphere(radius).ValueOr(Entity {});
    }

    template <PrimitiveSpawnSlice... Slices>
        requires (sizeof...(Slices) >= 1)
    auto SpawnSphere(float radius, const Slices&... slices) noexcept -> Entity {
        return TrySpawnSphere(radius, slices...).ValueOr(Entity {});
    }

    [[nodiscard]] auto TrySpawnCylinder(float radius = 0.5F, float height = 1.0F) noexcept -> Result<Entity> {
        return SpawnPrimitive(
            InChain(CylinderMeshDesc {.radius = radius, .height = height, .color = {0.8F, 0.4F, 0.2F, -1.0F}})
        );
    }

    template <PrimitiveSpawnSlice... Slices>
        requires (sizeof...(Slices) >= 1)
    [[nodiscard]] auto TrySpawnCylinder(float radius, float height, const Slices&... slices) noexcept -> Result<Entity> {
        return SpawnPrimitive(
            InChain(CylinderMeshDesc {.radius = radius, .height = height, .color = {0.8F, 0.4F, 0.2F, -1.0F}}, slices...)
        );
    }

    auto SpawnCylinder(float radius = 0.5F, float height = 1.0F) noexcept -> Entity {
        return TrySpawnCylinder(radius, height).ValueOr(Entity {});
    }

    template <PrimitiveSpawnSlice... Slices>
        requires (sizeof...(Slices) >= 1)
    auto SpawnCylinder(float radius, float height, const Slices&... slices) noexcept -> Entity {
        return TrySpawnCylinder(radius, height, slices...).ValueOr(Entity {});
    }

    [[nodiscard]] auto TrySpawnCone(float radius = 0.5F, float height = 1.0F) noexcept -> Result<Entity> {
        return SpawnPrimitive(InChain(ConeMeshDesc {.radius = radius, .height = height, .color = {0.8F, 0.4F, 0.2F, -1.0F}}));
    }

    template <PrimitiveSpawnSlice... Slices>
        requires (sizeof...(Slices) >= 1)
    [[nodiscard]] auto TrySpawnCone(float radius, float height, const Slices&... slices) noexcept -> Result<Entity> {
        return SpawnPrimitive(
            InChain(ConeMeshDesc {.radius = radius, .height = height, .color = {0.8F, 0.4F, 0.2F, -1.0F}}, slices...)
        );
    }

    auto SpawnCone(float radius = 0.5F, float height = 1.0F) noexcept -> Entity {
        return TrySpawnCone(radius, height).ValueOr(Entity {});
    }

    template <PrimitiveSpawnSlice... Slices>
        requires (sizeof...(Slices) >= 1)
    auto SpawnCone(float radius, float height, const Slices&... slices) noexcept -> Entity {
        return TrySpawnCone(radius, height, slices...).ValueOr(Entity {});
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
