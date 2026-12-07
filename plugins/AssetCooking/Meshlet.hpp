// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Zahlen/Render/Meshlet.hpp>
#include <Zahlen/Render/Vertex.hpp>
#include <cstddef>
#include <cstdint>
#include <span>

namespace ZHLN {

[[nodiscard]] MeshletBuildResult BuildMeshlets(
    std::span<const uint32_t> indices,
    const float*              positions,
    size_t                    vertexCount,
    size_t                    posStride
) noexcept;

[[nodiscard]] MeshletBuildResult BuildMeshlets(
    std::span<const uint32_t>       indices,
    std::span<const VertexPosition> positions
) noexcept;

[[nodiscard]] MeshletBuildResult BuildMeshlets(
    std::span<const VertexPosition> positions
) noexcept;

} // namespace ZHLN
