// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Zahlen/COM/AssetTypes.hpp>
#include <Zahlen/Core/COM/Types.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/Render/Vertex.hpp>
#include <cstdint>
#include <expected>
#include <span>
#include <type_traits>
#include <vector>

namespace ZHLN::Terrain {

enum class Type : uint8_t {
    Default = 0,
    Snow    = 1,
    Desert  = 2,
};

struct GenerateInfo {
    uint32_t sampleCount = 64;
    float    worldSize   = 70.0f;
    float    maxHeight   = 12.0f;
    Type     type        = Type::Default;
};

static_assert(std::is_standard_layout_v<GenerateInfo> && std::is_trivially_copyable_v<GenerateInfo>);

// Authoring-side heightfield and unindexed triangle streams. Never an engine
// component or COM ABI node; uploaded and deduplicated through
// ISceneResourceCache::AcquireStreams via SpawnTerrainTile.
struct Geometry {
    uint32_t                        sampleCount = 0;
    float                           worldSize   = 0.0f;
    std::vector<float>              heights;
    std::vector<VertexPosition>     positions;
    std::vector<VertexTangentFrame> frames;
    std::vector<VertexSurface>      surfaces;
};

[[nodiscard]] auto FromHeights(
    uint32_t sampleCount,
    float worldSize,
    std::span<const float> heights,
    std::span<const float> colorsRGBA = {}
) -> std::expected<Geometry, COM::Error>;

[[nodiscard]] auto Generate(const GenerateInfo& info = {}) -> std::expected<Geometry, COM::Error>;

// Bilinearly samples local height over [-worldSize/2, worldSize/2] on X and Z,
// clamping coordinates outside the grid. Returns 0 for an empty/invalid grid.
[[nodiscard]] auto SampleHeight(const Geometry& geometry, float localX, float localZ) noexcept -> float;

// Deterministic non-zero 64-bit content hash for ISceneResourceCache::AcquireStreams.
// Incorporates grid metadata, vertex streams, and the buildBLAS flag so distinct
// meshes never alias and identical tiles share a single cached upload.
[[nodiscard]] auto ContentKey(const Geometry& geometry, bool buildBLAS = true) noexcept -> CachedMeshID;

} // namespace ZHLN::Terrain
