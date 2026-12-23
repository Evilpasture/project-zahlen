// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Manager.hpp"
#include <Zahlen/Core/Hash.hpp>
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

auto AssetManager::ResolveSlot(PrefabID id) const noexcept -> uint32_t {
    const uint64_t raw = PrefabTag::Raw(id);
    if (raw == 0) return UINT32_MAX;
    const uint32_t indexPlusOne = static_cast<uint32_t>(raw & 0xFFFF'FFFFULL);
    const uint32_t generation   = static_cast<uint32_t>(raw >> 32u);
    if (indexPlusOne == 0 || generation == 0) return UINT32_MAX;
    const uint32_t index = indexPlusOne - 1u;
    if (index >= _prefabSlots.size()) return UINT32_MAX;
    const auto& slot = _prefabSlots[index];
    if (!slot.occupied || slot.generation != generation || !slot.prefab) return UINT32_MAX;
    return index;
}

auto AssetManager::FindPrefabByPath(std::string_view virtualPath) const noexcept -> PrefabID {
    if (virtualPath.empty()) return PrefabID {};
    const auto it = _prefabByPath.find(std::string(virtualPath));
    if (it == _prefabByPath.end()) return PrefabID {};
    return ResolveSlot(it->second) != UINT32_MAX ? it->second : PrefabID {};
}

auto AssetManager::BorrowCachedPrefab(PrefabID id) const noexcept -> ModelPrefab* {
    const uint32_t index = ResolveSlot(id);
    return index != UINT32_MAX ? _prefabSlots[index].prefab.get() : nullptr;
}

auto AssetManager::CachePrefab(std::string_view virtualPath, std::unique_ptr<ModelPrefab> prefab) -> PrefabID {
    if (!prefab) return PrefabID {};
    if (const PrefabID existing = FindPrefabByPath(virtualPath); existing.IsValid()) {
        return PrefabID {};
    }
    uint32_t index = 0;
    if (!_freePrefabSlots.empty()) {
        index = _freePrefabSlots.back();
        _freePrefabSlots.pop_back();
    } else {
        if (_prefabSlots.size() >= UINT32_MAX) return PrefabID {};
        index = static_cast<uint32_t>(_prefabSlots.size());
        _prefabSlots.emplace_back();
    }
    auto& slot = _prefabSlots[index];
    if (slot.generation == 0) slot.generation = 1;
    slot.occupied    = true;
    slot.virtualPath = std::string(virtualPath);
    slot.prefab      = std::move(prefab);
    RecordPrefabCollisionShapes(*slot.prefab);
    const PrefabID id = EncodePrefabID(index, slot.generation);
    _prefabByPath.insert_or_assign(slot.virtualPath, id);
    return id;
}

auto AssetManager::UnloadPrefab(PrefabID id, ISimulation* simulation) noexcept -> bool {
    const uint32_t index = ResolveSlot(id);
    if (index == UINT32_MAX) return false;
    auto& slot = _prefabSlots[index];
    std::unique_ptr<ModelPrefab> extracted = std::move(slot.prefab);
    _prefabByPath.erase(slot.virtualPath);
    slot.virtualPath.clear();
    slot.occupied = false;
    // Bump generation (skipping 0) so every previously handed-out PrefabID is
    // permanently stale even after this slot index is reused.
    slot.generation = slot.generation == UINT32_MAX ? 1u : (slot.generation + 1u);
    _freePrefabSlots.push_back(index);
    ReleasePrefabCollisionShapes(*extracted, simulation);
    // ~ModelPrefab() -> ~PrefabGPUOwnership() releases GPU resources if live.
    return true;
}

void AssetManager::RecordPrefabCollisionShapes(const ModelPrefab& prefab) {
    ForEachPrefabCollisionShape(prefab, [this](Physics::CollisionShapeID id) {
        auto [it, inserted] = _shapeRefs.try_emplace(id, ShapeRefEntry {.slotIndex = _cachedCollisionShapes.size(), .refCount = 0});
        if (inserted) {
            _cachedCollisionShapes.push_back(id);
        }
        ++it->second.refCount;
    });
}

void AssetManager::ReleasePrefabCollisionShapes(const ModelPrefab& prefab, ISimulation* simulation) noexcept {
    ForEachPrefabCollisionShape(prefab, [this, simulation](Physics::CollisionShapeID id) {
        const auto it = _shapeRefs.find(id);
        if (it == _shapeRefs.end()) return;
        if (--it->second.refCount != 0) return;

        const size_t slot = it->second.slotIndex;
        const size_t last = _cachedCollisionShapes.size() - 1;
        if (slot != last) {
            const Physics::CollisionShapeID moved = _cachedCollisionShapes[last];
            _cachedCollisionShapes[slot]          = moved;
            if (const auto movedIt = _shapeRefs.find(moved); movedIt != _shapeRefs.end()) {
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

void AssetManager::ClearCache(ISimulation* simulation) noexcept {
    if (simulation != nullptr) {
        for (const Physics::CollisionShapeID id: CachedCollisionShapes()) {
            simulation->DestroyTriangleMeshShape(id);
        }
    }
    // ~ModelPrefab() -> ~PrefabGPUOwnership() releases every prefab's GPU resources.
    _prefabByPath.clear();
    _freePrefabSlots.clear();
    for (uint32_t i = 0; i < static_cast<uint32_t>(_prefabSlots.size()); ++i) {
        auto& slot = _prefabSlots[i];
        slot.prefab.reset();
        slot.virtualPath.clear();
        if (slot.occupied) {
            slot.occupied   = false;
            slot.generation = slot.generation == UINT32_MAX ? 1u : (slot.generation + 1u);
        }
        _freePrefabSlots.push_back(i);
    }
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
    _environmentImages.Insert(Hash64(key), std::make_unique<EnvironmentImage>(std::move(image)));
    return true;
}

auto AssetManager::FindEnvironmentImage(std::string_view key) const noexcept -> std::optional<EnvironmentImageView> {
    if (key.empty()) {
        return std::nullopt;
    }
    return _environmentImages.With(Hash64(key), [](const EnvironmentImage& image) {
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
