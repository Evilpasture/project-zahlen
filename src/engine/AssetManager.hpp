// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later


#pragma once

#include <engine/AssetCache.hpp>
#include <Zahlen/Render/CookedFormats.hpp>
#include <Zahlen/Render/EnvironmentImage.hpp>
#include <Zahlen/Core/Optional.hpp>
#include <concepts>
#include <utility>
#include <Zahlen/Core/Span.hpp>
#include <Zahlen/Core/String.hpp>
#include <engine/ModelPrefab.hpp>
#include <Zahlen/Asset/AssetID.hpp>
#include <Zahlen/Render/RenderIDs.hpp>
#include <Zahlen/Physics/PhysicsIDs.hpp>
#include <core/ErrorCode.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/Math/Vec4.hpp>
#include <Zahlen/Render/Types.hpp>
#include <render/Material.hpp>
#include <render/Mesh.hpp>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ZHLN {

namespace Renderer {
class RenderContext;
} // namespace Renderer

namespace Remote {
class AsyncAssetFetcher;
}

enum class ProceduralShape : uint8_t { Box, Plane, Sphere, Cylinder, Cone };

// Geometry only: a procedural mesh carries no appearance. Vertex paint is
// neutral white; what the mesh looks like is the material's business.
struct ProceduralMeshRecipe {
    ProceduralShape shape      = ProceduralShape::Box;
    FVec3           dimensions = FVec3::Zero();
    bool            buildBLAS  = true;
};

struct ProceduralMaterialRecipe {
    FVec4 color     = {1.0f, 1.0f, 1.0f, 1.0f};
    float roughness = 0.3f;
    float metallic  = 0.1f;
};

[[nodiscard]] auto HashProceduralMeshID(const ProceduralMeshRecipe& recipe) noexcept -> AssetID;
[[nodiscard]] auto HashProceduralMaterialID(const ProceduralMaterialRecipe& recipe) noexcept -> MaterialID;
[[nodiscard]] auto HashMaterialOverrideID(const Renderer::Material& material) noexcept -> MaterialID;
[[nodiscard]] auto HashMaterialBuildDescID(const Renderer::MaterialBuildDesc& desc) noexcept -> MaterialID;

// No caller outside the engine names this type: a host holds an AssetLibrary
// (Engine::Assets()), a graph node gets one from its bundle, and every public
// signature in include/ that used to take an AssetManager& takes the capability.
//
// It is still exported because the build-tree tools that reproduce the cook path
// -- utils/zcook, and the suites that check what it wrote -- link its objects
// directly instead of going through an Engine. Exported for linkage, not offered
// as API: adding it to a new signature is what the boundary check exists to
// catch.
class AssetManager {
  public:
    AssetManager() = default;
    ~AssetManager();

    AssetManager(const AssetManager&)            = delete;
    AssetManager& operator=(const AssetManager&) = delete;

    // This class owns bytes, never storage: a host opens the file through its
    // own IAssetFileProvider and hands the importer the decoded result. There is
    // no mount table, no path lookup and no file handle anywhere below this
    // line -- the engine cannot name a virtual path any more.
    // Installs an immutable snapshot, replacing any previous revision for this
    // ID. Rejects invalid IDs, nonfinite vertices, bad indices and meshes with
    // no distinct-index triangle. This is structural validation, not a Jolt
    // bake: geometrically degenerate meshes can still fail body creation.
    // No I/O is performed.
    [[nodiscard]] auto CacheCollisionMesh(CollisionAssetID id, Physics::MeshGeometry geometry) -> bool;
    [[nodiscard]] auto FindCollisionMesh(CollisionAssetID id) const noexcept -> std::shared_ptr<const Physics::MeshGeometry>;

    // Non-owning borrow of a cached prefab. Invalidated by ClearCache() or
    // device-loss recovery; prefer WithCachedPrefab when the whole read must
    // be atomic with respect to the cache lock.
    [[nodiscard]] auto GetCachedPrefab(uint64_t hash) -> ZHLN::Optional<ModelPrefab&>;
    [[nodiscard]] auto GetCachedPrefab(uint64_t hash) const noexcept -> ZHLN::Optional<const ModelPrefab&>;

    // Scoped visit: the cache's lock is held for the whole callback, so
    // nothing borrowed outlives a Clear() or a cache move.
    template <typename Fn>
        requires std::invocable<Fn, const ModelPrefab&>
    [[nodiscard]] auto WithCachedPrefab(uint64_t hash, Fn&& fn) const {
        return _prefabCache.With(hash, std::forward<Fn>(fn));
    }

    // Explicitly borrowed, non-owning pointer for the importer/PrefabFactory
    // paths that hand a prefab back to a caller. Invalidated by ClearCache()
    // or device-loss recovery; never retain it across such a boundary.
    [[nodiscard]] auto BorrowCachedPrefab(uint64_t hash) const noexcept -> ModelPrefab*;
    // Bind the uploading renderer via UseRenderContext before caching a prefab
    // whose parts contain GPU meshes (Kernel already does this for Engine users).
    void CachePrefab(uint64_t hash, ModelPrefab* prefab);
    void CachePrefab(uint64_t hash, std::unique_ptr<ModelPrefab> prefab);

    // The application or an optional asset tool supplies prepared linear RGBA
    // pixels under the key named by EnvironmentMapComponent::source. Core does
    // not read files or decode radiance formats. Zero dimensions and mismatched
    // pixel counts are rejected without changing the cache; RenderContext also
    // enforces its GPU bake size limit. A zero contentHash is valid: the
    // renderer hashes the pixels when needed.
    [[nodiscard]] auto CacheEnvironmentImage(std::string_view key, EnvironmentImage image) -> bool;
    // Missing keys do not trigger I/O. The returned pixels are borrowed until
    // ClearCache or AssetManager destruction; registering a new image for a key
    // leaves earlier views alive until then.
    [[nodiscard]] auto FindEnvironmentImage(std::string_view key) const noexcept -> std::optional<EnvironmentImageView>;

    // Procedural primitive meshes and default materials cached by deterministic
    // AssetID/MaterialID. Recipes survive device-loss recovery so
    // RebuildVulkanResources can recreate their GPU buffers without storing
    // mesh handles on ECS components.
    [[nodiscard]] auto FindProceduralMesh(AssetID id) const noexcept -> std::optional<Renderer::Mesh>;
    [[nodiscard]] auto FindProceduralMeshHandle(AssetID id) const noexcept -> MeshID;
    void               CacheProceduralMesh(AssetID id, const ProceduralMeshRecipe& recipe, const Renderer::Mesh& mesh, MeshID meshHandle = {});
    [[nodiscard]] auto FindProceduralMaterial(MaterialID id) const noexcept -> std::optional<Renderer::Material>;
    void               CacheProceduralMaterial(MaterialID id, const ProceduralMaterialRecipe& recipe, const Renderer::Material& material);
    [[nodiscard]] auto CopyProceduralMeshRecipes() const -> std::vector<std::pair<AssetID, ProceduralMeshRecipe>>;
    [[nodiscard]] auto CopyProceduralMaterialRecipes() const -> std::vector<std::pair<MaterialID, ProceduralMaterialRecipe>>;

    // Cached model parts own their GPU buffers, shared by all instances of
    // each prefab. The context must outlive the cache (Kernel enforces this).
    // Importers bind their context before caching newly uploaded parts.
    void UseRenderContext(Renderer::RenderContext& ctx) noexcept;
    // Drop old-device handles without issuing GPU work; Kernel calls this
    // before destroying the context during device-loss recovery.
    void InvalidateGPUMeshes() noexcept;
    // Evicts prefabs and releases their meshes. As with the existing raw
    // ModelPrefab* API, first remove scene instances referencing those prefabs.
    void ClearCache() noexcept;

    uint32_t GetCachedPrefabs(ModelPrefab** outPrefabs, uint32_t maxCount);

    void SetRemoteFetcher(Remote::AsyncAssetFetcher* fetcher) noexcept {
        _remoteFetcher = fetcher;
    }

    [[nodiscard]] auto RemoteFetcher() const noexcept -> Remote::AsyncAssetFetcher* {
        return _remoteFetcher;
    }

  private:
    struct ProceduralMeshEntry {
        ProceduralMeshRecipe recipe {};
        Renderer::Mesh       mesh {};
        MeshID               meshHandle {};
    };
    struct ProceduralMaterialEntry {
        ProceduralMaterialRecipe recipe {};
        Renderer::Material       material {};
    };

    void ReleaseCachedMeshBuffers() noexcept;

    // Borrowed from Kernel/GLTF's upload context, never a renderer-owned
    // mesh ledger. Cleared before the context is replaced on device loss.
    Renderer::RenderContext*   _renderContext = nullptr;
    Remote::AsyncAssetFetcher* _remoteFetcher = nullptr;

    // An outer lock makes lookup-or-insert atomic; FS::AssetCache pins the
    // shared snapshot while visitors take copies under its own lock.
    mutable ZHLN::Mutex _collisionMutex {};
    FS::AssetCache<std::shared_ptr<const Physics::MeshGeometry>> _collisionMeshes;
    FS::AssetCache<ModelPrefab> _prefabCache;
    FS::AssetCache<EnvironmentImage> _environmentImages;

    mutable ZHLN::Mutex _proceduralMutex {};
    std::unordered_map<AssetID, ProceduralMeshEntry>        _proceduralMeshes;
    std::unordered_map<MaterialID, ProceduralMaterialEntry> _proceduralMaterials;
};

}
