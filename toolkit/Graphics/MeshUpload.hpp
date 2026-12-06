// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Graphics/MeshUpload.hpp
//
// Turning streams a caller already holds into buffers a caller then owns. This
// is the whole of "mesh creation" now: eight CreateBuffer calls and, if the
// caller wants to trace it, one BuildBufferBLAS. The engine has no part in it
// and keeps no record of it -- there is nothing to register, nothing to look
// up later, and nothing to invalidate.
//
// It is inline and it lives in a header because it holds no state: a library
// that offered this as a function would only be a place for a registry to grow
// back.
//
//     const MeshBuffers box = ZHLN::MeshUpload::Upload(graphics, streams, {.buildBLAS = true});
//     ...
//     ZHLN::MeshUpload::Destroy(graphics, box);   // when the caller is done
//
// Pre-cooked meshlet streams may be attached via Streams::WithMeshlets and are
// uploaded through IGraphicsDevice::CreateMeshletBuffer + CreateBuffer. Cooking
// itself stays above the engine (this header never invokes BuildMeshlets). A
// mesh with meshletCount == 0 is a complete, drawable mesh on the vertex path.

#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/Math/Math3D.hpp>
#include <Zahlen/Render/Meshlet.hpp>
#include <Zahlen/Render/Vertex.hpp>
#include <Zahlen/Render/RenderIDs.hpp>
#include <Zahlen/Render/Types.hpp>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

namespace ZHLN::MeshUpload {

// The streams of one mesh, as the caller decoded them. `positions` is the only
// required one; `indexSize` is 0 (unindexed), 2 (uint16_t) or 4 (uint32_t).
// Optional pre-cooked meshlet streams must either all be empty or all populated.
struct Streams {
    std::span<const VertexPosition>     positions {};
    std::span<const VertexTangentFrame> tangentFrames {};
    std::span<const VertexSurface>      surfaces {};
    std::span<const VertexSkin>         skin {};
    std::span<const std::byte>          indices {};
    uint8_t                             indexSize = 0;
    std::span<const Render::Meshlet>        meshlets {};
    std::span<const uint32_t>           meshletVertices {};
    std::span<const uint8_t>            meshletTriangles {};

    [[nodiscard]] static auto Unindexed(
        std::span<const VertexPosition>     positions,
        std::span<const VertexTangentFrame> tangentFrames = {},
        std::span<const VertexSurface>      surfaces      = {},
        std::span<const VertexSkin>         skin          = {}
    ) noexcept -> Streams {
        return {.positions = positions, .tangentFrames = tangentFrames, .surfaces = surfaces, .skin = skin};
    }

    [[nodiscard]] static auto Indexed16(
        std::span<const VertexPosition>     positions,
        std::span<const uint16_t>           indices16,
        std::span<const VertexTangentFrame> tangentFrames = {},
        std::span<const VertexSurface>      surfaces      = {},
        std::span<const VertexSkin>         skin          = {}
    ) noexcept -> Streams {
        const auto bytes = std::as_bytes(indices16);
        return {
            .positions     = positions,
            .tangentFrames = tangentFrames,
            .surfaces      = surfaces,
            .skin          = skin,
            .indices       = bytes,
            .indexSize     = 2,
        };
    }

    [[nodiscard]] static auto Indexed32(
        std::span<const VertexPosition>     positions,
        std::span<const uint32_t>           indices32,
        std::span<const VertexTangentFrame> tangentFrames = {},
        std::span<const VertexSurface>      surfaces      = {},
        std::span<const VertexSkin>         skin          = {}
    ) noexcept -> Streams {
        const auto bytes = std::as_bytes(indices32);
        return {
            .positions     = positions,
            .tangentFrames = tangentFrames,
            .surfaces      = surfaces,
            .skin          = skin,
            .indices       = bytes,
            .indexSize     = 4,
        };
    }

    // Chooses Unindexed when `indices32` is empty and Indexed32 otherwise.
    [[nodiscard]] static auto From(
        std::span<const VertexPosition>     positions,
        std::span<const uint32_t>           indices32,
        std::span<const VertexTangentFrame> tangentFrames = {},
        std::span<const VertexSurface>      surfaces      = {},
        std::span<const VertexSkin>         skin          = {}
    ) noexcept -> Streams {
        if (indices32.empty()) {
            return Unindexed(positions, tangentFrames, surfaces, skin);
        }
        return Indexed32(positions, indices32, tangentFrames, surfaces, skin);
    }

    // Attaches pre-cooked meshlet spans without copying or invoking BuildMeshlets.
    [[nodiscard]] auto WithMeshlets(
        std::span<const Render::Meshlet> descriptors,
        std::span<const uint32_t>    vertices,
        std::span<const uint8_t>     triangles
    ) const noexcept -> Streams {
        Streams copy          = *this;
        copy.meshlets         = descriptors;
        copy.meshletVertices  = vertices;
        copy.meshletTriangles = triangles;
        return copy;
    }

    [[nodiscard]] auto WithMeshlets(const MeshletBuildResult& built) const noexcept -> Streams {
        return WithMeshlets(built.meshlets, built.vertices, built.triangles);
    }
};

struct Options {
    // A ray-traceable mesh costs a BLAS build. Off unless the caller traces it.
    bool buildBLAS = false;
    // A caller that decoded geometry without shading streams still wants a
    // complete vertex layout. Neutral frames are a *caller-side* floor: the
    // engine will not invent them, and nothing downstream has to check.
    bool fillMissingStreams = true;
};

// Declared before Upload because a failed upload cleans up through it.
inline void Destroy(COM::IGraphicsDevice& graphics, const MeshBuffers& buffers) noexcept;

namespace TemplatedDetail {

template <typename T>
[[nodiscard]] inline auto Bytes(std::span<const T> values) noexcept -> COM::Span<const std::byte> {
    return COM::Span<const std::byte>(reinterpret_cast<const std::byte*>(values.data()), values.size() * sizeof(T));
}

} // namespace TemplatedDetail

// Uploads every stream into its own buffer. On any failure the buffers created
// so far are destroyed and an invalid set is returned, so a half-uploaded mesh
// is not a state the caller has to check for twice.
[[nodiscard]] inline auto Upload(COM::IGraphicsDevice& graphics, const Streams& streams, Options options = {}) -> MeshBuffers {
    const size_t vertexCount = streams.positions.size();
    if (vertexCount == 0 || streams.positions.data() == nullptr) {
        return {};
    }
    if ((streams.indexSize != 0 && streams.indexSize != 2 && streams.indexSize != 4) ||
        (streams.indexSize == 0 && !streams.indices.empty()) || (streams.indexSize != 0 && streams.indices.empty()) ||
        (streams.indexSize != 0 && streams.indices.size() % streams.indexSize != 0)) {
        return {};
    }
    if ((!streams.tangentFrames.empty() && streams.tangentFrames.size() != vertexCount) ||
        (!streams.surfaces.empty() && streams.surfaces.size() != vertexCount) ||
        (!streams.skin.empty() && streams.skin.size() != vertexCount)) {
        return {};
    }
    const bool anyMeshlet =
        !streams.meshlets.empty() || !streams.meshletVertices.empty() || !streams.meshletTriangles.empty();
    const bool allMeshlet =
        !streams.meshlets.empty() && streams.meshlets.data() != nullptr &&
        !streams.meshletVertices.empty() && streams.meshletVertices.data() != nullptr &&
        !streams.meshletTriangles.empty() && streams.meshletTriangles.data() != nullptr;
    if (anyMeshlet && !allMeshlet) {
        return {};
    }

    MeshBuffers buffers {};
    const auto  destroy = [&graphics, &buffers] {
        Destroy(graphics, buffers);
        return MeshBuffers {};
    };

    const auto positions =
        graphics.CreateBuffer(BufferUsage::Vertex, TemplatedDetail::Bytes(streams.positions), sizeof(VertexPosition));
    if (!positions.HasValue()) {
        return {};
    }
    buffers.positions   = positions.Value();
    buffers.vertexCount = static_cast<uint32_t>(vertexCount);

    std::vector<VertexTangentFrame> neutralFrames;
    std::span<const VertexTangentFrame> frames = streams.tangentFrames;
    if (frames.empty() && options.fillMissingStreams) {
        neutralFrames.assign(
            vertexCount,
            VertexTangentFrame {
                .normal  = Math::PackNormal(0.0f, 1.0f, 0.0f),
                .tangent = Math::PackNormal(1.0f, 0.0f, 0.0f, 1.0f),
            }
        );
        frames = neutralFrames;
    }
    if (!frames.empty()) {
        const auto uploaded = graphics.CreateBuffer(BufferUsage::Vertex, TemplatedDetail::Bytes(frames), sizeof(VertexTangentFrame));
        if (!uploaded.HasValue()) {
            return destroy();
        }
        buffers.tangentFrames = uploaded.Value();
    }

    std::vector<VertexSurface>         neutralSurfaces;
    std::span<const VertexSurface>     surfaces = streams.surfaces;
    if (surfaces.empty() && options.fillMissingStreams) {
        neutralSurfaces.assign(
            vertexCount,
            VertexSurface {
                .uv    = Math::PackUV(0.0f, 0.0f),
                .color = Math::PackColor(1.0f, 1.0f, 1.0f, 1.0f),
                .uv1   = Math::PackUV(0.0f, 0.0f),
            }
        );
        surfaces = neutralSurfaces;
    }
    if (!surfaces.empty()) {
        const auto uploaded = graphics.CreateBuffer(BufferUsage::Vertex, TemplatedDetail::Bytes(surfaces), sizeof(VertexSurface));
        if (!uploaded.HasValue()) {
            return destroy();
        }
        buffers.surfaces = uploaded.Value();
    }

    if (!streams.skin.empty()) {
        const auto uploaded = graphics.CreateBuffer(BufferUsage::Vertex, TemplatedDetail::Bytes(streams.skin), sizeof(VertexSkin));
        if (!uploaded.HasValue()) {
            return destroy();
        }
        buffers.skin = uploaded.Value();
    }

    if (streams.indexSize != 0) {
        // One index format downstream beats two: widen here, where the bytes are.
        const size_t          indexCount = streams.indices.size() / streams.indexSize;
        std::vector<uint32_t> widened(indexCount);
        if (streams.indexSize == 4) {
            std::memcpy(widened.data(), streams.indices.data(), streams.indices.size());
        } else {
            for (size_t i = 0; i < indexCount; ++i) {
                uint16_t index16 = 0;
                std::memcpy(&index16, streams.indices.data() + i * sizeof(uint16_t), sizeof(uint16_t));
                widened[i] = index16;
            }
        }
        const auto uploaded = graphics.CreateBuffer(BufferUsage::Index, TemplatedDetail::Bytes(std::span<const uint32_t>(widened)), sizeof(uint32_t));
        if (!uploaded.HasValue()) {
            return destroy();
        }
        buffers.indices    = uploaded.Value();
        buffers.indexCount = static_cast<uint32_t>(widened.size());
    }

    if (allMeshlet) {
        const auto meshlets = graphics.CreateMeshletBuffer(
            COM::Span<const Render::Meshlet>(streams.meshlets.data(), streams.meshlets.size())
        );
        if (!meshlets.HasValue()) {
            return destroy();
        }
        buffers.meshlets = meshlets.Value();

        const auto meshletVertices = graphics.CreateBuffer(
            BufferUsage::Storage, TemplatedDetail::Bytes(streams.meshletVertices), sizeof(uint32_t)
        );
        if (!meshletVertices.HasValue()) {
            return destroy();
        }
        buffers.meshletVertices = meshletVertices.Value();

        const auto meshletTriangles = graphics.CreateBuffer(
            BufferUsage::Storage, TemplatedDetail::Bytes(streams.meshletTriangles), sizeof(uint8_t)
        );
        if (!meshletTriangles.HasValue()) {
            return destroy();
        }
        buffers.meshletTriangles = meshletTriangles.Value();
        buffers.meshletCount     = static_cast<uint32_t>(streams.meshlets.size());
    }

    if (options.buildBLAS &&
        !graphics.BuildBufferBLAS(buffers.positions, buffers.vertexCount, buffers.indices, buffers.indexCount).HasValue()) {
        return destroy();
    }
    return buffers;
}

// Destroys every buffer in the set. The caller owns them, so the caller ends
// them; nothing else can know a mesh exists.
inline void Destroy(COM::IGraphicsDevice& graphics, const MeshBuffers& buffers) noexcept {
    for (const BufferID handle:
         {buffers.positions, buffers.tangentFrames, buffers.surfaces, buffers.skin, buffers.indices, buffers.meshlets,
          buffers.meshletVertices, buffers.meshletTriangles}) {
        if (handle.IsValid()) {
            graphics.DestroyBuffer(handle);
        }
    }
}

} // namespace ZHLN::MeshUpload
