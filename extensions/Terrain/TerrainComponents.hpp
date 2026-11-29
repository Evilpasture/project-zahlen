// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

// Procedural terrain: the heightmap store, the ECS component and the handle
// type. Core keeps the generic pieces this is built on (the heightfield
// collider in PhysicsContext, meshlet/indexed rendering in RenderContext);
// the snow/mountain generator and its bookkeeping live here.
#pragma once

#include <Zahlen/Core/Array.hpp>
#include <Zahlen/Core/ResourceID.hpp>
#include <cstdint>
#include <type_traits>

namespace ZHLN::Terrain {

struct TerrainTag {};
using TerrainID = ZHLN::ResourceID<TerrainTag, 0>;
static_assert(sizeof(TerrainID) == 8 && std::is_standard_layout_v<TerrainID> && std::is_trivially_copyable_v<TerrainID>);

enum class Type : uint8_t { Default = 0, Snow = 1, Desert = 2 };

// Heightmap + coloring owned by the terrain slot table (TerrainSystem).
// The ECS component below references one of these by handle. Terrain's
// cleanup pass retires slots before Engine::ClearScene; standalone scenes
// must call TerrainSystem::ReleaseTerrainData before Registry::Clear.
struct Data {
    uint32_t           sampleCount = 128;
    float              worldSize   = 280.0f;
    float              maxHeight   = 35.0f;
    ZHLN::Array<float> heights;
    ZHLN::Array<float> colors;
};

struct Component {
    uint32_t  sampleCount = 128;
    float     worldSize   = 280.0f;
    float     maxHeight   = 35.0f;
    float     roughness   = 0.85f;
    float     metallic    = 0.05f;
    TerrainID terrainID {};
};

} // namespace ZHLN::Terrain
