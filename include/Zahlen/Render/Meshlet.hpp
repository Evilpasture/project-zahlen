// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>
#include <Zahlen/Core/FixedArray.hpp>
#include <cstdint>
#include <type_traits>
#include <vector>

namespace ZHLN {

inline constexpr uint32_t kMeshletMaxVertices  = 64;
inline constexpr uint32_t kMeshletMaxTriangles = 124;
inline constexpr float    kMeshletConeWeight   = 0.5f;
inline constexpr uint32_t kMeshletsPerTaskGroup = 32;
inline constexpr uint32_t kMeshShaderGroupSize = 64;

// One meshlet as logic, not GPU wire layout: the offsets, counts and bounds
// produced by the offline meshlet cooker. Host code -- the offline .zmesh
// cooker, the runtime importers, the tests -- carries and serializes these
// directly; inside the renderer, GpuPack::PackMeshlet converts them
// field-by-field into the Slang-generated GPUMeshlet at upload time.
namespace Render {

struct Meshlet {
    uint32_t vertexOffset;
    uint32_t triangleOffset;
    uint32_t vertexCount;
    uint32_t triangleCount;

    FixedArray<float, 3> sphereCenter;
    float                sphereRadius;

    FixedArray<float, 3> coneApex;
    FixedArray<float, 3> coneAxis;
    float                coneCutoff;

    constexpr auto operator==(const Meshlet&) const noexcept -> bool = default;
};

static_assert(
    sizeof(Meshlet) == 60 && std::is_trivially_copyable_v<Meshlet>,
    "Render::Meshlet cooked .zmesh record layout drifted"
);

} // namespace Render

struct MeshletBuildResult {
    std::vector<Render::Meshlet> meshlets;
    std::vector<uint32_t>   vertices;
    std::vector<uint8_t>    triangles;

    [[nodiscard]] bool Empty() const noexcept {
        return meshlets.empty();
    }

    constexpr auto operator==(const MeshletBuildResult&) const noexcept -> bool = default;
};

}
