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

struct Mesh {
    BufferID posBuffer {};
    BufferID tangentFrameBuffer {};
    BufferID surfaceBuffer {};
    BufferID skinBuffer {};
    BufferID indexBuffer {};
    uint32_t vertexCount = 0;
    uint32_t indexCount  = 0;

    BufferID meshletBuffer {};
    BufferID meshletVertexBuffer {};
    BufferID meshletTriBuffer {};
    uint32_t meshletCount = 0;
};

} // namespace ZHLN::Renderer
