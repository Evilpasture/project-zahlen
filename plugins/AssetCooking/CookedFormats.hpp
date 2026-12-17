// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Wire layout of cooked mesh and animation containers, private to
// plugins/AssetCooking (mirroring CookedRadianceFormat.hpp and
// extensions/FileSystem/PakFormat.hpp). Not part of the engine SDK.

#include <cstdint>
#include <type_traits>

namespace ZHLN {

#pragma pack(push, 1)

// Version 8 payload: positions[vertexCount], tangentFrames[vertexCount],
// surfaces[vertexCount], optional skins[vertexCount], indices[indexCount],
// then the three logical meshlet streams (Render::Meshlet[meshletCount],
// meshletVertices[meshletVertexCount], meshletTriangles[meshletTriByteCount]).
// All vertices use independent SoA buffers.
struct CookedMeshHeader {
    uint32_t magic;
    uint32_t version;
    float    boundingBoxMin[3];
    float    boundingBoxMax[3];
    uint32_t vertexCount;
    uint32_t indexCount;
    uint32_t hasSkin;
    uint32_t meshletCount;
    uint32_t meshletVertexCount;
    uint32_t meshletTriByteCount;
};

struct CookedAnimHeader {
    uint32_t magic;
    uint32_t version;
    float    duration;
    uint32_t loop;
    uint32_t trackCount;
};

struct CookedAnimTrack {
    uint64_t targetNodeHash;
    uint32_t pathType;
    uint32_t keyCount;
    uint32_t timeOffset;
    uint32_t valueOffset;
};

#pragma pack(pop)

static_assert(std::is_standard_layout_v<CookedMeshHeader> && std::is_trivially_copyable_v<CookedMeshHeader>);
static_assert(std::is_standard_layout_v<CookedAnimHeader> && std::is_trivially_copyable_v<CookedAnimHeader>);
static_assert(std::is_standard_layout_v<CookedAnimTrack> && std::is_trivially_copyable_v<CookedAnimTrack>);
static_assert(sizeof(CookedMeshHeader) == 56, "CookedMeshHeader is the .zmesh header ABI.");
static_assert(sizeof(CookedAnimHeader) == 20, "CookedAnimHeader is the .zanim header ABI.");
static_assert(sizeof(CookedAnimTrack) == 24, "CookedAnimTrack is the .zanim track ABI.");

} // namespace ZHLN
