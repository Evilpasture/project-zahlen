// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "AssetCache.hpp"
#include "ModelPrefab.hpp"
#include <Zahlen/COM/ISimulation.hpp>
#include <Zahlen/Physics/PhysicsIDs.hpp>
#include <Zahlen/Render/EnvironmentImage.hpp>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ZHLN::Assets {

class AssetManager {
  public:
    AssetManager()  = default;
    ~AssetManager() = default;

    AssetManager(const AssetManager&)            = delete;
    AssetManager& operator=(const AssetManager&) = delete;

    // Contiguous, deduplicated view of every valid CollisionShapeID currently
    // referenced by cached prefabs. Valid until the next CachePrefab(),
    // UnloadPrefab(), or ClearCache() call.
    [[nodiscard]] auto CachedCollisionShapes() const noexcept -> std::span<const Physics::CollisionShapeID> {
        return _cachedCollisionShapes;
    }

    [[nodiscard]] auto BorrowCachedPrefab(uint64_t hash) const noexcept -> ModelPrefab*;
    void               CachePrefab(uint64_t hash, std::unique_ptr<ModelPrefab> prefab);

    // Removes a single cached prefab (its RAII PrefabGPUOwnership releases
    // owned GPU resources when on the live device generation) and destroys any
    // triangle-mesh collision shapes whose refcount drops to zero.
    [[nodiscard]] auto UnloadPrefab(uint64_t hash, ISimulation* simulation) noexcept -> bool;

    [[nodiscard]] auto CacheEnvironmentImage(std::string_view key, EnvironmentImage image) -> bool;
    [[nodiscard]] auto FindEnvironmentImage(std::string_view key) const noexcept -> std::optional<EnvironmentImageView>;

    void ClearCache(ISimulation* simulation) noexcept;

  private:
    struct ShapeRefEntry {
        size_t   slotIndex = 0;
        uint32_t refCount  = 0;
    };

    void RecordPrefabCollisionShapes(const ModelPrefab& prefab);
    void ReleasePrefabCollisionShapes(const ModelPrefab& prefab, ISimulation* simulation) noexcept;

    AssetCache<ModelPrefab, false>              _prefabCache;
    AssetCache<EnvironmentImage, true>          _environmentImages;
    std::vector<Physics::CollisionShapeID>      _cachedCollisionShapes;
    std::unordered_map<Physics::CollisionShapeID, ShapeRefEntry> _shapeRefs;
};

} // namespace ZHLN::Assets
