// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Cache.hpp"
#include "ModelPrefab.hpp"
#include <Zahlen/COM/AssetTypes.hpp>
#include <Zahlen/COM/ISimulation.hpp>
#include <Zahlen/Physics/IDs.hpp>
#include <Zahlen/Render/EnvironmentImage.hpp>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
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

    [[nodiscard]] auto FindPrefabByPath(std::string_view virtualPath) const noexcept -> PrefabID;
    [[nodiscard]] auto BorrowCachedPrefab(PrefabID id) const noexcept -> ModelPrefab*;
    [[nodiscard]] auto CachePrefab(std::string_view virtualPath, std::unique_ptr<ModelPrefab> prefab) -> PrefabID;

    // Removes a single cached prefab (its RAII PrefabGPUOwnership releases
    // owned GPU resources when on the live device generation), bumps its slot
    // generation so stale PrefabIDs never alias future entries, and destroys any
    // triangle-mesh collision shapes whose refcount drops to zero.
    [[nodiscard]] auto UnloadPrefab(PrefabID id, ISimulation* simulation) noexcept -> bool;

    [[nodiscard]] auto CacheEnvironmentImage(std::string_view key, EnvironmentImage image) -> bool;
    [[nodiscard]] auto FindEnvironmentImage(std::string_view key) const noexcept -> std::optional<EnvironmentImageView>;

    void ClearCache(ISimulation* simulation) noexcept;

  private:
    struct PrefabSlot {
        uint32_t                     generation = 1;
        bool                         occupied   = false;
        std::string                  virtualPath;
        std::unique_ptr<ModelPrefab> prefab;
    };

    struct ShapeRefEntry {
        size_t   slotIndex = 0;
        uint32_t refCount  = 0;
    };

    [[nodiscard]] static constexpr auto EncodePrefabID(uint32_t index, uint32_t generation) noexcept -> PrefabID {
        return PrefabID {(static_cast<uint64_t>(generation) << 32u) | static_cast<uint64_t>(index + 1u)};
    }
    [[nodiscard]] auto ResolveSlot(PrefabID id) const noexcept -> uint32_t;

    void RecordPrefabCollisionShapes(const ModelPrefab& prefab);
    void ReleasePrefabCollisionShapes(const ModelPrefab& prefab, ISimulation* simulation) noexcept;

    std::vector<PrefabSlot>                                      _prefabSlots;
    std::vector<uint32_t>                                        _freePrefabSlots;
    std::unordered_map<std::string, PrefabID>                    _prefabByPath;
    AssetCache<EnvironmentImage, true>                           _environmentImages;
    std::vector<Physics::CollisionShapeID>                       _cachedCollisionShapes;
    std::unordered_map<Physics::CollisionShapeID, ShapeRefEntry> _shapeRefs;
};

} // namespace ZHLN::Assets
