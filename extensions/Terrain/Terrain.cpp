// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Terrain.hpp"

#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/ISimulation.hpp>
#include <Zahlen/Physics/PhysicsShapes.hpp>
#include <Zahlen/Physics/PhysicsValues.hpp>
#include <Zahlen/Render/PrimitiveResources.hpp>
#include <cmath>

namespace ZHLN::Terrain {
namespace {

[[nodiscard]] bool IsFiniteVec(DVec3 v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

[[nodiscard]] bool ValidGeometry(const Geometry& g) noexcept {
    if (g.sampleCount < 2 || g.sampleCount > 2048 || !std::isfinite(g.worldSize) || g.worldSize <= 0.0f) {
        return false;
    }
    const size_t expectedHeights = static_cast<size_t>(g.sampleCount) * static_cast<size_t>(g.sampleCount);
    if (g.heights.size() != expectedHeights || g.positions.empty()) {
        return false;
    }
    if (!g.frames.empty() && g.frames.size() != g.positions.size()) return false;
    if (!g.surfaces.empty() && g.surfaces.size() != g.positions.size()) return false;
    return true;
}

} // namespace

auto SpawnTerrainTile(
    IEngine& engine,
    ISceneResourceCache& cache,
    const Geometry& geometry,
    const TileConfig& config
) -> COM::Result<Entity> {
    auto* entities = engine.Entities();
    if (entities == nullptr) return COM::Error::InvalidArgument;
    if (!ValidGeometry(geometry) || !IsFiniteVec(config.position) ||
        !std::isfinite(config.roughness) || config.roughness < 0.0f || config.roughness > 1.0f ||
        !std::isfinite(config.metallic) || config.metallic < 0.0f || config.metallic > 1.0f ||
        !std::isfinite(config.maxHeight) || config.maxHeight < 0.0f) {
        return COM::Error::InvalidArgument;
    }
    if (config.createCollider && engine.Simulation() == nullptr) {
        return COM::Error::InvalidArgument;
    }

    MeshStreams streams = MeshStreams::Unindexed(geometry.positions, geometry.frames, geometry.surfaces);
    streams.buildBLAS   = config.buildBLAS;
    const CachedMeshID key = ContentKey(geometry, config.buildBLAS);

    MaterialConfig material = MaterialConfig::Basic();
    material.roughness      = config.roughness;
    material.metallic       = config.metallic;

    const Physics::Pose pose {.position = config.position};
    Entity              entity {};
    if (config.createCollider) {
        const Physics::HeightField collider {
            .heights     = COM::Span<const float>(geometry.heights.data(), geometry.heights.size()),
            .sampleCount = geometry.sampleCount,
            .worldSize   = geometry.worldSize,
        };
        entity = PrimitiveResources::SpawnStreamMesh(engine, cache, key, streams, collider, pose, material);
    } else {
        entity = PrimitiveResources::SpawnStreamMesh(engine, cache, key, streams, pose, material);
    }
    if (entity == Entity {}) {
        return COM::Error::SubsystemFailure;
    }

    const TileComponent tile {
        .worldSize = geometry.worldSize,
        .maxHeight = config.maxHeight,
        .roughness = config.roughness,
        .metallic  = config.metallic,
    };
    if (entities->Attach(entity, tile) == nullptr) {
        entities->Despawn(entity);
        return COM::Error::AllocationFailed;
    }
    return entity;
}

auto SpawnTerrainTile(
    IEngine& engine,
    ISceneResourceCache& cache,
    const TileConfig& config
) -> COM::Result<Entity> {
    const auto geometry = Generate(GenerateInfo {
        .sampleCount = config.sampleCount,
        .worldSize   = config.worldSize,
        .maxHeight   = config.maxHeight,
        .type        = config.type,
    });
    if (!geometry.has_value()) {
        return geometry.error();
    }
    return SpawnTerrainTile(engine, cache, *geometry, config);
}

} // namespace ZHLN::Terrain
