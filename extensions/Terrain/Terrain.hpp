// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "TerrainGeometry.hpp"

#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/ISceneResourceCache.hpp>
#include <Zahlen/Core/COM/Types.hpp>
#include <Zahlen/ECS/Entity.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <cstdint>
#include <type_traits>

namespace ZHLN::Terrain {

// Authored tile metadata stored on a spawned terrain entity. Owns no GPU
// handles or physics bodies; both are bound to the entity lifetime through
// ISceneResourceCache and StaticBodyComponent.
struct TileComponent {
    float worldSize = 70.0f;
    float maxHeight = 12.0f;
    float roughness = 0.85f;
    float metallic  = 0.0f;
};

static_assert(std::is_standard_layout_v<TileComponent> && std::is_trivially_copyable_v<TileComponent>);

struct TileConfig {
    uint32_t sampleCount    = 64;
    float    worldSize      = 70.0f;
    float    maxHeight      = 12.0f;
    Type     type           = Type::Default;
    DVec3    position {};
    float    roughness      = 0.85f;
    float    metallic       = 0.0f;
    bool     buildBLAS      = true;
    bool     createCollider = true;
};

static_assert(std::is_standard_layout_v<TileConfig> && std::is_trivially_copyable_v<TileConfig>);

// Spawns a terrain tile from pre-built Geometry (from Generate or FromHeights).
// Uploads and binds the mesh/material through ISceneResourceCache and, when
// config.createCollider is true, attaches a matching Physics::HeightField
// static body. Despawning the returned entity releases all bound resources.
[[nodiscard]] auto SpawnTerrainTile(
    IEngine& engine,
    ISceneResourceCache& cache,
    const Geometry& geometry,
    const TileConfig& config = {}
) -> COM::Result<Entity>;

// Generates procedural heightfield Geometry according to config and spawns a
// terrain tile entity owning all mesh, material, and collider lifetimes.
[[nodiscard]] auto SpawnTerrainTile(
    IEngine& engine,
    ISceneResourceCache& cache,
    const TileConfig& config = {}
) -> COM::Result<Entity>;

} // namespace ZHLN::Terrain
