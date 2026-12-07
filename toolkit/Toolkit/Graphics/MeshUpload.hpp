// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Toolkit/Graphics/MeshUpload.hpp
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
//     const auto box = ZHLN::MeshUpload::Upload(graphics, streams, {.buildBLAS = true});
//     if (box.HasValue()) {
//         ...
//         ZHLN::MeshUpload::Destroy(graphics, box.Value());   // when done
//     }
//
// Pre-cooked meshlet streams may be attached via Streams::WithMeshlets and are
// uploaded through IGraphicsDevice::CreateMeshletBuffer + CreateBuffer. Cooking
// itself stays above the engine (this header never invokes BuildMeshlets). A
// mesh with meshletCount == 0 is a complete, drawable mesh on the vertex path.

#include <Zahlen/COM/GraphicsTypes.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/Core/COM/Types.hpp>
#include <Zahlen/Math/Math3D.hpp>
#include <Zahlen/Render/Meshlet.hpp>
#include <Zahlen/Render/RenderIDs.hpp>
#include <Zahlen/Render/Types.hpp>
#include <Zahlen/Render/Vertex.hpp>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

namespace ZHLN::MeshUpload {

// Unified with the canonical fixed-layout ZHLN::MeshStreams descriptor in
// <Zahlen/COM/GraphicsTypes.hpp> so direct upload callers and
// ISceneResourceCache::AcquireStreams share one type with zero conversion and
// without coupling MeshUpload to ISceneResourceCache.
// Note: `Upload()` honors `Options::buildBLAS` (not `streams.buildBLAS`), while
// `ISceneResourceCache::AcquireStreams()` reads `streams.buildBLAS` /
// `streams.buildMeshlets` directly from the chained descriptor.
using Streams = ZHLN::MeshStreams;

struct Options {
    // A ray-traceable mesh costs a BLAS build. Off unless the caller traces it.
    bool buildBLAS = false;
    // A caller that decoded geometry without shading streams still wants a
    // complete vertex layout. Neutral frames are a *caller-side* floor: the
    // engine will not invent them, and nothing downstream has to check.
    bool fillMissingStreams = true;
};

// Declared before Upload because a failed upload cleans up through it.
inline void Destroy(IGraphicsDevice& graphics, const MeshBuffers& buffers) noexcept;

// Uploads every stream into its own buffer. On any failure, buffers created so
// far are destroyed and the exact COM::Error is returned, so a half-uploaded
// mesh is never exposed to callers.
[[nodiscard]] inline auto Upload(IGraphicsDevice& graphics, const Streams& streams, Options options = {})
    -> COM::Result<MeshBuffers> {
    const size_t vertexCount = streams.positions.size;
    if (vertexCount == 0 || streams.positions.data == nullptr) {
        return COM::Error::InvalidArgument;
    }
    if ((streams.indexSize != 0 && streams.indexSize != 2 && streams.indexSize != 4) ||
        (streams.indexSize == 0 && !streams.indices.empty()) ||
        (streams.indexSize != 0 && (streams.indices.empty() || streams.indices.data == nullptr)) ||
        (streams.indexSize != 0 && streams.indices.size % streams.indexSize != 0)) {
        return COM::Error::InvalidArgument;
    }
    if ((!streams.tangentFrames.empty() && (streams.tangentFrames.data == nullptr || streams.tangentFrames.size != vertexCount)) ||
        (!streams.surfaces.empty() && (streams.surfaces.data == nullptr || streams.surfaces.size != vertexCount)) ||
        (!streams.skin.empty() && (streams.skin.data == nullptr || streams.skin.size != vertexCount))) {
        return COM::Error::InvalidArgument;
    }
    const bool anyMeshlet =
        !streams.meshlets.empty() || !streams.meshletVertices.empty() || !streams.meshletTriangles.empty();
    const bool allMeshlet =
        !streams.meshlets.empty() && streams.meshlets.data != nullptr &&
        !streams.meshletVertices.empty() && streams.meshletVertices.data != nullptr &&
        !streams.meshletTriangles.empty() && streams.meshletTriangles.data != nullptr;
    if (anyMeshlet && !allMeshlet) {
        return COM::Error::InvalidArgument;
    }

    MeshBuffers buffers {};
    const auto  fail = [&graphics, &buffers](COM::Error error) noexcept -> COM::Result<MeshBuffers> {
        Destroy(graphics, buffers);
        return error;
    };

    const auto positions = graphics.CreateBuffer(BufferUsage::Vertex, std::span<const VertexPosition>(streams.positions));
    if (!positions.HasValue()) {
        return positions.Error();
    }
    buffers.positions   = positions.Value();
    buffers.vertexCount = static_cast<uint32_t>(vertexCount);

    std::vector<VertexTangentFrame>     neutralFrames;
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
        const auto uploaded = graphics.CreateBuffer(BufferUsage::Vertex, frames);
        if (!uploaded.HasValue()) {
            return fail(uploaded.Error());
        }
        buffers.tangentFrames = uploaded.Value();
    }

    std::vector<VertexSurface>     neutralSurfaces;
    std::span<const VertexSurface> surfaces = streams.surfaces;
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
        const auto uploaded = graphics.CreateBuffer(BufferUsage::Vertex, surfaces);
        if (!uploaded.HasValue()) {
            return fail(uploaded.Error());
        }
        buffers.surfaces = uploaded.Value();
    }

    if (!streams.skin.empty()) {
        const auto uploaded = graphics.CreateBuffer(BufferUsage::Vertex, std::span<const VertexSkin>(streams.skin));
        if (!uploaded.HasValue()) {
            return fail(uploaded.Error());
        }
        buffers.skin = uploaded.Value();
    }

    if (streams.indexSize != 0) {
        // One index format downstream beats two: widen here, where the bytes are.
        const size_t          indexCount = streams.indices.size / streams.indexSize;
        std::vector<uint32_t> widened(indexCount);
        if (streams.indexSize == 4) {
            std::memcpy(widened.data(), streams.indices.data, streams.indices.size);
        } else {
            for (size_t i = 0; i < indexCount; ++i) {
                uint16_t index16 = 0;
                std::memcpy(&index16, streams.indices.data + i * sizeof(uint16_t), sizeof(uint16_t));
                widened[i] = index16;
            }
        }
        const auto uploaded = graphics.CreateBuffer(BufferUsage::Index, widened);
        if (!uploaded.HasValue()) {
            return fail(uploaded.Error());
        }
        buffers.indices    = uploaded.Value();
        buffers.indexCount = static_cast<uint32_t>(widened.size());
    }

    if (allMeshlet) {
        const auto meshlets = graphics.CreateMeshletBuffer(streams.meshlets);
        if (!meshlets.HasValue()) {
            return fail(meshlets.Error());
        }
        buffers.meshlets = meshlets.Value();

        const auto meshletVertices =
            graphics.CreateBuffer(BufferUsage::Storage, std::span<const uint32_t>(streams.meshletVertices));
        if (!meshletVertices.HasValue()) {
            return fail(meshletVertices.Error());
        }
        buffers.meshletVertices = meshletVertices.Value();

        const auto meshletTriangles =
            graphics.CreateBuffer(BufferUsage::Storage, std::span<const uint8_t>(streams.meshletTriangles));
        if (!meshletTriangles.HasValue()) {
            return fail(meshletTriangles.Error());
        }
        buffers.meshletTriangles = meshletTriangles.Value();
        buffers.meshletCount     = static_cast<uint32_t>(streams.meshlets.size);
    }

    if (options.buildBLAS) {
        const auto blas = graphics.BuildBufferBLAS(buffers.positions, buffers.vertexCount, buffers.indices, buffers.indexCount);
        if (!blas.HasValue()) {
            return fail(blas.Error());
        }
    }
    return buffers;
}

// Destroys every buffer in the set. The caller owns them, so the caller ends
// them; nothing else can know a mesh exists.
inline void Destroy(IGraphicsDevice& graphics, const MeshBuffers& buffers) noexcept {
    for (const BufferID handle:
         {buffers.positions, buffers.tangentFrames, buffers.surfaces, buffers.skin, buffers.indices, buffers.meshlets,
          buffers.meshletVertices, buffers.meshletTriangles}) {
        if (handle.IsValid()) {
            graphics.DestroyBuffer(handle);
        }
    }
}

} // namespace ZHLN::MeshUpload
