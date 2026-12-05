// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Zahlen/Render/RenderIDs.hpp>
#include <cstdint>

namespace ZHLN::Renderer {

struct MeshletStreams {
    BufferID meshlets {};
    BufferID vertices {};
    BufferID triangles {};
    uint32_t count = 0;

    [[nodiscard]] constexpr auto Valid() const noexcept -> bool {
        return count != 0 && meshlets.IsValid() && vertices.IsValid() && triangles.IsValid();
    }
};

// A mesh in the renderer is exactly the buffer set the caller uploaded: no
// handle, no copy, no lookup. The name survives because the draw path says
// "mesh" and means these eight buffers.
using Mesh = ZHLN::MeshBuffers;

} // namespace ZHLN::Renderer
