// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "AssetManager.hpp"
#include <Zahlen/Asset/AssetID.hpp>
#include <cmath>
#include <cstddef>
#include <limits>
#include <type_traits>
#include <utility>
#include <variant>

namespace ZHLN::Assets {

namespace {

template <typename Fn>
void ForEachPrefabCollisionShape(const ModelPrefab& prefab, Fn&& fn) noexcept {
    for (const auto& part: prefab.parts) {
        std::visit(
            [&](const auto& shape) {
                using S = std::remove_cvref_t<decltype(shape)>;
                if constexpr (std::is_same_v<S, Physics::CollisionShapeID>) {
                    if (shape.IsValid()) fn(shape);
                } else if constexpr (std::is_same_v<S, OwnedCompound>) {
                    for (const auto& child: shape.children) {
                        if (const auto* mesh = std::get_if<Physics::Placed<Physics::CollisionShapeID>>(&child)) {
                            if (mesh->shape.IsValid()) fn(mesh->shape);
                        }
                    }
                }
            },
            part.meshCollider
        );
    }
}

} // namespace

auto AssetManager::BorrowCachedPrefab(uint64_t hash) const noexcept -> ModelPrefab* {
    ModelPrefab* found = nullptr;
    _prefabCache.With(hash, [&](ModelPrefab& prefab) { found = &prefab; });
    return found;
}

void AssetManager::CachePrefab(uint64_t hash, std::unique_ptr<ModelPrefab> prefab) {
    if (!prefab) return;
    RecordPrefabCollisionShapes(*prefab);
    _prefabCache.Insert(hash, std::move(prefab));
}

auto AssetManager::UnloadPrefab(uint64_t hash, COM::ISimulation* simulation) noexcept -> bool {
    std::unique_ptr<ModelPrefab> extracted = _prefabCache.Extract(hash);
    if (!extracted) return false;
    ReleasePrefabCollisionShapes(*extracted, simulation);
    // ~ModelPrefab() -> ~PrefabGPUOwnership() releases GPU resources if live.
    return true;
}

void AssetManager::RecordPrefabCollisionShapes(const ModelPrefab& prefab) {
    ForEachPrefabCollisionShape(prefab, [this](Physics::CollisionShapeID id) {
        auto [it, inserted] = _shapeRefs.try_emplace(id.raw, ShapeRefEntry {.slotIndex = _cachedCollisionShapes.size(), .refCount = 0});
        if (inserted) {
            _cachedCollisionShapes.push_back(id);
        }
        ++it->second.refCount;
    });
}

void AssetManager::ReleasePrefabCollisionShapes(const ModelPrefab& prefab, COM::ISimulation* simulation) noexcept {
    ForEachPrefabCollisionShape(prefab, [this, simulation](Physics::CollisionShapeID id) {
        const auto it = _shapeRefs.find(id.raw);
        if (it == _shapeRefs.end()) return;
        if (--it->second.refCount != 0) return;

        const size_t slot = it->second.slotIndex;
        const size_t last = _cachedCollisionShapes.size() - 1;
        if (slot != last) {
            const Physics::CollisionShapeID moved = _cachedCollisionShapes[last];
            _cachedCollisionShapes[slot]          = moved;
            if (const auto movedIt = _shapeRefs.find(moved.raw); movedIt != _shapeRefs.end()) {
                movedIt->second.slotIndex = slot;
            }
        }
        _cachedCollisionShapes.pop_back();
        _shapeRefs.erase(it);

        if (simulation != nullptr) {
            simulation->DestroyTriangleMeshShape(id);
        }
    });
}

void AssetManager::ClearCache(COM::ISimulation* simulation) noexcept {
    if (simulation != nullptr) {
        for (const Physics::CollisionShapeID id: CachedCollisionShapes()) {
            simulation->DestroyTriangleMeshShape(id);
        }
    }
    // ~ModelPrefab() -> ~PrefabGPUOwnership() releases every prefab's GPU resources.
    _prefabCache.Clear();
    _environmentImages.Clear();
    _cachedCollisionShapes.clear();
    _shapeRefs.clear();
}

auto AssetManager::CacheEnvironmentImage(std::string_view key, EnvironmentImage image) -> bool {
    if (key.empty() || image.width == 0 || image.height == 0 ||
        static_cast<size_t>(image.width) > std::numeric_limits<size_t>::max() / 4u / image.height ||
        image.rgba.size() != static_cast<size_t>(image.width) * image.height * 4u ||
        (!image.lightingRgba.empty() && image.lightingRgba.size() != image.rgba.size()) ||
        (image.hasSun && image.lightingRgba.empty())) {
        return false;
    }
    if (image.hasSun) {
        float directionLength = 0.0f;
        for (int c = 0; c < 3; ++c) {
            const float dir      = image.sun.direction[c];
            const float strength = image.sun.irradiance[c];
            if (!std::isfinite(dir) || !std::isfinite(strength) || strength < 0.0f) {
                return false;
            }
            directionLength += dir * dir;
        }
        if (!std::isfinite(directionLength) || std::abs(directionLength - 1.0f) > 0.01f) {
            return false;
        }
        for (const auto& coeff: image.sun.diffuseSH) {
            for (float channel: coeff) {
                if (!std::isfinite(channel)) {
                    return false;
                }
            }
        }
    }
    _environmentImages.Insert(HashAssetPath(key), std::make_unique<EnvironmentImage>(std::move(image)));
    return true;
}

auto AssetManager::FindEnvironmentImage(std::string_view key) const noexcept -> std::optional<EnvironmentImageView> {
    if (key.empty()) {
        return std::nullopt;
    }
    return _environmentImages.With(HashAssetPath(key), [](const EnvironmentImage& image) {
        return EnvironmentImageView {
            .rgba         = image.rgba,
            .lightingRgba = image.lightingRgba,
            .sun          = image.hasSun ? Optional<const EnvironmentSun&>(image.sun) : Optional<const EnvironmentSun&> {},
            .width        = image.width,
            .height       = image.height,
            .contentHash  = image.contentHash,
        };
    });
}

} // namespace ZHLN::Assets
