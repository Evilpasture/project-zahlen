// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Companion cook-and-upload helper layered on top of the public upload-only
// MeshUpload.hpp and the standalone zahlen_meshlet static archive. Keep
// Zahlen/Render/MeshUpload.hpp free of meshoptimizer dependencies.

#include <AssetCooking/Meshlet.hpp>
#include <Zahlen/Render/MeshUpload.hpp>
#include <Zahlen/Render/Meshlet.hpp>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

namespace ZHLN::MeshUpload {

[[nodiscard]] inline auto CookMeshlets(const Streams& streams) -> MeshletBuildResult {
    if (streams.positions.empty() || streams.positions.data() == nullptr) {
        return {};
    }
    const std::span<const VertexPosition> positions(streams.positions);
    if (streams.indexSize == 4 && !streams.indices.empty() && streams.indices.data() != nullptr &&
        streams.indices.size() % sizeof(uint32_t) == 0) {
        std::vector<uint32_t> widened(streams.indices.size() / sizeof(uint32_t));
        std::memcpy(widened.data(), streams.indices.data(), streams.indices.size());
        return BuildMeshlets(std::span<const uint32_t> {widened}, positions);
    }
    if (streams.indexSize == 2 && !streams.indices.empty() && streams.indices.data() != nullptr &&
        streams.indices.size() % sizeof(uint16_t) == 0) {
        const size_t          count = streams.indices.size() / sizeof(uint16_t);
        std::vector<uint32_t> widened(count);
        for (size_t i = 0; i < count; ++i) {
            uint16_t value = 0;
            std::memcpy(&value, streams.indices.data() + i * sizeof(uint16_t), sizeof(uint16_t));
            widened[i] = value;
        }
        return BuildMeshlets(std::span<const uint32_t> {widened}, positions);
    }
    return BuildMeshlets(positions);
}

[[nodiscard]] inline auto UploadWithMeshlets(
    IGraphicsDevice& graphics,
    const Streams&   streams,
    Options          options = {}
) -> COM::Result<MeshBuffers> {
    if (!streams.meshlets.empty()) {
        return Upload(graphics, streams, options);
    }
    const MeshletBuildResult cooked = CookMeshlets(streams);
    if (!cooked.Empty() && !cooked.vertices.empty() && !cooked.triangles.empty()) {
        return Upload(graphics, streams.WithMeshlets(cooked), options);
    }
    return Upload(graphics, streams, options);
}

} // namespace ZHLN::MeshUpload
