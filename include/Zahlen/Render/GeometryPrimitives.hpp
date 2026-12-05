// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/Render/GeometryPrimitives.hpp
//
// The shapes a scene needs before any asset exists: a box to stand on, a
// sphere to throw, a plane to catch shadows. They are *geometry*, generated on
// the CPU, and they stop being geometry the moment they leave this header.
//
// This file is deliberately at the bottom of the dependency graph: it includes
// the vertex vocabulary, the packing helpers and the standard library, and
// nothing else. No Jolt, no RenderContext, no AssetManager, no Vulkan, no COM,
// no mesh allocator. `MakeBox` cannot upload, register, cache or spawn anything
// -- it fills vectors and returns them -- so there is exactly one way for a mesh
// to reach the GPU: whoever called it uploads the streams through
// COM::IGraphicsDevice::UploadMesh, the same door a glTF importer uses for
// decoded vertex data.
//
//     auto box = GeometryPrimitives::MakeBox({0.5f, 0.5f, 0.5f});
//     auto id  = gfx.UploadMesh(SceneSpawn::Streams(box), /*buildBLAS=*/true);
//
// The COM::MeshStreamsDesc that UploadMesh takes is spelled at the seam, in
// <Zahlen/Engine/SceneSpawn.hpp>, so this header names no COM type and every
// layer -- including the ones that may not cross the seam -- can include it.
// That view points into the MeshData, so the MeshData must outlive the call.
// Copy it into a mesh cache if you need it later; nothing here writes to a
// global.
//
// The generators are the ones the engine used to keep behind
// PrefabFactory/MeshBuilder, moved out unchanged (same tessellation, same UVs,
// same winding, same fallback material colour) so a scene built from them looks
// exactly as it did.

#include <Zahlen/Math/Math3D.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/Math/Vec4.hpp>
#include <Zahlen/Render/Vertex.hpp>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace ZHLN::GeometryPrimitives {

inline constexpr float kPi = 3.14159265358979323846f;

// Owned vertex data for one mesh. Indexed meshes fill `indices`; unindexed ones
// leave it empty, and the streams view built from it then carries no index
// stream at all (`indexSize == 0`).
struct MeshData {
    std::vector<ZHLN::VertexPosition>     positions;
    std::vector<ZHLN::VertexTangentFrame> tangentFrames;
    std::vector<ZHLN::VertexSurface>      surfaces;
    std::vector<uint32_t>                 indices;

    [[nodiscard]] auto VertexCount() const noexcept -> size_t {
        return positions.size();
    }

    [[nodiscard]] auto IndexCount() const noexcept -> size_t {
        return indices.size();
    }

    [[nodiscard]] bool Empty() const noexcept {
        return positions.empty();
    }

    // Radius of a sphere centred on the origin that contains every vertex. The
    // renderer wants one number per draw, and the caller that generated the
    // geometry is the one that knows it.
    [[nodiscard]] auto BoundsRadius() const noexcept -> float {
        float radius = 0.0f;
        for (const auto& vertex: positions) {
            const float x     = vertex.position[0];
            const float y     = vertex.position[1];
            const float z     = vertex.position[2];
            const float reach = std::sqrt(x * x + y * y + z * z);
            radius            = reach > radius ? reach : radius;
        }
        return radius;
    }

    void Reserve(size_t vertexCount) {
        positions.reserve(vertexCount);
        tangentFrames.reserve(vertexCount);
        surfaces.reserve(vertexCount);
    }

    // Appends one vertex and returns its index. The three streams always grow
    // together, so the vertex counts can never disagree at upload time.
    auto Push(const FVec3& position, const FVec3& normal, const FVec3& tangent, float u, float v, FVec4 color) -> uint32_t {
        positions.push_back({.position = {position.x, position.y, position.z}});
        tangentFrames.push_back({
            .normal = Math::PackNormal(normal.x, normal.y, normal.z),
            .tangent = Math::PackNormal(tangent.x, tangent.y, tangent.z),
        });
        surfaces.push_back({
            .uv = Math::PackUV(u, v),
            .color = Math::PackColor(color.x, color.y, color.z, color.w),
            .uv1 = Math::PackUV(0.0f, 0.0f),
        });
        return static_cast<uint32_t>(positions.size() - 1);
    }

    void Push(const FVec3& position, Packed1010102 normal, Packed1010102 tangent, PackedHalf2 uv, PackedRGBA8 color) {
        positions.push_back({.position = {position.x, position.y, position.z}});
        tangentFrames.push_back({.normal = normal, .tangent = tangent});
        surfaces.push_back({.uv = uv, .color = color});
    }

    void Triangle(uint32_t a, uint32_t b, uint32_t c) {
        indices.insert(indices.end(), {a, b, c});
    }

    void Quad(uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
        indices.insert(indices.end(), {a, b, c, c, b, d});
    }
};

// The smallest extent a generator will build. A zero-radius sphere or a
// zero-height tube has no surface at all, so sphere, cylinder and cone clamp
// here; plane and box take what they are given, as their builders always did,
// because a degenerate quad still has four corners a caller may be debugging.
inline constexpr float kMinimumExtent = 1e-4f;

[[nodiscard]] inline auto ClampExtent(float value) noexcept -> float {
    return value > kMinimumExtent ? value : kMinimumExtent;
}

// The engine's smallest mesh: four vertices, four triangles, pointing nowhere
// in particular. Kept at unit extent, as the dozen call sites that debug-draw a
// tetrahedron expect.
[[nodiscard]] inline auto MakeTetrahedron(FVec4 color = FVec4 {1.0f, 1.0f, 1.0f, 1.0f}) -> MeshData {
    static constexpr float kUnitTetra[4][3] = {{1.0f, 1.0f, 1.0f}, {-1.0f, -1.0f, 1.0f}, {-1.0f, 1.0f, -1.0f}, {1.0f, -1.0f, -1.0f}};
    static constexpr uint32_t kUnitTetraIndices[12] = {0, 1, 2, 0, 3, 1, 0, 2, 3, 1, 3, 2};

    MeshData mesh;
    mesh.Reserve(4);
    const Packed1010102 normal  = Math::PackNormal(0.0f, 1.0f, 0.0f);
    const Packed1010102 tangent = Math::PackNormal(1.0f, 0.0f, 0.0f, 1.0f);
    const PackedRGBA8   rgba    = Math::PackColor(color.x, color.y, color.z, color.w);
    for (const auto& v : kUnitTetra) {
        mesh.Push(FVec3 {v[0], v[1], v[2]}, normal, tangent, Math::PackUV(0.0f, 0.0f), rgba);
    }
    for (uint32_t index : kUnitTetraIndices) {
        mesh.indices.push_back(index);
    }
    return mesh;
}

// A horizontal quad of half-size `extent`, facing +Y, one triangle pair.
[[nodiscard]] inline auto MakePlane(float extent = 10.0f, FVec4 color = FVec4 {1.0f, 1.0f, 1.0f, 1.0f}) -> MeshData {
    const float e = extent;

    const Packed1010102 normal  = Math::PackNormal(0.0f, 1.0f, 0.0f);
    const Packed1010102 tangent = Math::PackNormal(1.0f, 0.0f, 0.0f, 1.0f);
    const PackedRGBA8   rgba    = Math::PackColor(color.x, color.y, color.z, color.w);

    static constexpr float kCorners[6][3] = {
        {-1.0f, 0.0f, 1.0f}, {1.0f, 0.0f, 1.0f},  {1.0f, 0.0f, -1.0f},
        {1.0f, 0.0f, -1.0f}, {-1.0f, 0.0f, -1.0f}, {-1.0f, 0.0f, 1.0f},
    };
    static constexpr float kUVs[6][2] = {{0, 1}, {1, 1}, {1, 0}, {1, 0}, {0, 0}, {0, 1}};

    MeshData mesh;
    mesh.Reserve(6);
    for (size_t i = 0; i < 6; ++i) {
        mesh.Push(
            FVec3 {kCorners[i][0] * e, 0.0f, kCorners[i][2] * e}, normal, tangent, Math::PackUV(kUVs[i][0], kUVs[i][1]), rgba
        );
    }
    return mesh;
}

// Six quads, one per face, each with its own normal/tangent frame. Unindexed,
// like every other primitive the engine generated.
[[nodiscard]] inline auto MakeBox(FVec3 halfExtents = FVec3 {0.5f, 0.5f, 0.5f}, FVec4 color = FVec4 {1.0f, 1.0f, 1.0f, 1.0f}) -> MeshData {
    const float x = halfExtents.x;
    const float y = halfExtents.y;
    const float z = halfExtents.z;

    const PackedRGBA8 rgba = Math::PackColor(color.x, color.y, color.z, color.w);

    const Packed1010102 nZ  = Math::PackNormal(0, 0, 1);
    const Packed1010102 tZ  = Math::PackNormal(1, 0, 0, 1);
    const Packed1010102 nNZ = Math::PackNormal(0, 0, -1);
    const Packed1010102 tNZ = Math::PackNormal(-1, 0, 0, 1);
    const Packed1010102 nY  = Math::PackNormal(0, 1, 0);
    const Packed1010102 tY  = Math::PackNormal(1, 0, 0, 1);
    const Packed1010102 nNY = Math::PackNormal(0, -1, 0);
    const Packed1010102 tNY = Math::PackNormal(1, 0, 0, 1);
    const Packed1010102 nX  = Math::PackNormal(1, 0, 0);
    const Packed1010102 tX  = Math::PackNormal(0, 0, -1, 1);
    const Packed1010102 nNX = Math::PackNormal(-1, 0, 0);
    const Packed1010102 tNX = Math::PackNormal(0, 0, 1, 1);

    static constexpr float kCorners[36][3] = {
        {-1, -1, 1},  {1, -1, 1},  {1, 1, 1},   {1, 1, 1},   {-1, 1, 1},  {-1, -1, 1},
        {1, -1, -1},  {-1, -1, -1}, {-1, 1, -1}, {-1, 1, -1}, {1, 1, -1},  {1, -1, -1},
        {-1, 1, 1},   {1, 1, 1},   {1, 1, -1},  {1, 1, -1},  {-1, 1, -1}, {-1, 1, 1},
        {-1, -1, -1}, {1, -1, -1},  {1, -1, 1},  {1, -1, 1},  {-1, -1, 1}, {-1, -1, -1},
        {1, -1, 1},   {1, -1, -1},  {1, 1, -1},  {1, 1, -1},  {1, 1, 1},   {1, -1, 1},
        {-1, -1, -1}, {-1, -1, 1},  {-1, 1, 1},  {-1, 1, 1},  {-1, 1, -1}, {-1, -1, -1},
    };
    static constexpr float kUVs[36][2] = {
        {0, 1}, {1, 1}, {1, 0}, {1, 0}, {0, 0}, {0, 1},
        {0, 1}, {1, 1}, {1, 0}, {1, 0}, {0, 0}, {0, 1},
        {0, 1}, {1, 1}, {1, 0}, {1, 0}, {0, 0}, {0, 1},
        {0, 1}, {1, 1}, {1, 0}, {1, 0}, {0, 0}, {0, 1},
        {0, 1}, {1, 1}, {1, 0}, {1, 0}, {0, 0}, {0, 1},
        {0, 1}, {1, 1}, {1, 0}, {1, 0}, {0, 0}, {0, 1},
    };
    const Packed1010102 kNormals[36] = {
        nZ, nZ, nZ, nZ, nZ, nZ,   nNZ, nNZ, nNZ, nNZ, nNZ, nNZ,
        nY, nY, nY, nY, nY, nY,   nNY, nNY, nNY, nNY, nNY, nNY,
        nX, nX, nX, nX, nX, nX,   nNX, nNX, nNX, nNX, nNX, nNX,
    };
    const Packed1010102 kTangents[36] = {
        tZ, tZ, tZ, tZ, tZ, tZ,   tNZ, tNZ, tNZ, tNZ, tNZ, tNZ,
        tY, tY, tY, tY, tY, tY,   tNY, tNY, tNY, tNY, tNY, tNY,
        tX, tX, tX, tX, tX, tX,   tNX, tNX, tNX, tNX, tNX, tNX,
    };
    MeshData mesh;
    mesh.Reserve(36);
    for (size_t i = 0; i < 36; ++i) {
        mesh.Push(
            FVec3 {kCorners[i][0] * x, kCorners[i][1] * y, kCorners[i][2] * z},
            kNormals[i],
            kTangents[i],
            Math::PackUV(kUVs[i][0], kUVs[i][1]),
            rgba
        );
    }
    return mesh;
}

// Latitude/longitude sphere, 12 rings by 24 segments, indexed. Degenerate
// triangles at the poles are skipped exactly as before.
[[nodiscard]] inline auto MakeSphere(float radius = 0.5f, FVec4 color = FVec4 {1.0f, 1.0f, 1.0f, 1.0f}) -> MeshData {
    constexpr int kRings    = 12;
    constexpr int kSegments = 24;
    const float   r         = ClampExtent(radius);
    const PackedRGBA8 rgba  = Math::PackColor(color.x, color.y, color.z, color.w);

    MeshData mesh;
    mesh.Reserve(static_cast<size_t>((kRings + 1) * (kSegments + 1)));

    for (int iy = 0; iy <= kRings; ++iy) {
        const float v   = static_cast<float>(iy) / static_cast<float>(kRings);
        const float phi = (v - 0.5f) * kPi;
        const float y   = std::sin(phi);
        const float rr  = std::cos(phi);
        for (int ix = 0; ix <= kSegments; ++ix) {
            const float u     = static_cast<float>(ix) / static_cast<float>(kSegments);
            const float theta = u * 2.0f * kPi;
            const FVec3 n(rr * std::cos(theta), y, rr * std::sin(theta));
            mesh.Push(
                FVec3 {n.x * r, n.y * r, n.z * r},
                Math::PackNormal(n.x, n.y, n.z),
                Math::PackNormal(-std::sin(theta), 0.0f, std::cos(theta)),
                Math::PackUV(u, v),
                rgba
            );
        }
    }

    for (int iy = 0; iy < kRings; ++iy) {
        for (int ix = 0; ix < kSegments; ++ix) {
            const uint32_t a  = static_cast<uint32_t>(iy * (kSegments + 1) + ix);
            const uint32_t b  = a + 1;
            const uint32_t cc = a + static_cast<uint32_t>(kSegments + 1);
            const uint32_t d  = cc + 1;
            if (iy != 0) {
                mesh.Triangle(a, cc, b);
            }
            if (iy != kRings - 1) {
                mesh.Triangle(b, cc, d);
            }
        }
    }
    return mesh;
}

// A capped tube: 24-segment side wall plus two centre-fanned caps.
[[nodiscard]] inline auto
    MakeCylinder(float radius = 0.5f, float height = 1.0f, FVec4 color = FVec4 {1.0f, 1.0f, 1.0f, 1.0f}) -> MeshData {
    constexpr int kSegments = 24;
    const float   r         = ClampExtent(radius);
    const float   hy        = ClampExtent(height) * 0.5f;
    const PackedRGBA8 rgba  = Math::PackColor(color.x, color.y, color.z, color.w);

    MeshData mesh;
    mesh.Reserve(static_cast<size_t>((kSegments + 1) * 2 + (kSegments + 1) * 2 + 2));

    for (int ix = 0; ix <= kSegments; ++ix) {
        const float u     = static_cast<float>(ix) / static_cast<float>(kSegments);
        const float theta = u * 2.0f * kPi;
        const FVec3 n {std::cos(theta), 0.0f, std::sin(theta)};
        const FVec3 t {-std::sin(theta), 0.0f, std::cos(theta)};
        mesh.Push(FVec3 {n.x * r, -hy, n.z * r}, n, t, u, 0.0f, color);
        mesh.Push(FVec3 {n.x * r, hy, n.z * r}, n, t, u, 1.0f, color);
    }
    for (int ix = 0; ix < kSegments; ++ix) {
        const uint32_t a = static_cast<uint32_t>(ix * 2);
        const uint32_t b = a + 2;
        mesh.Quad(a, a + 1, b, b + 1);
    }

    for (int sign = 0; sign < 2; ++sign) {
        const float    y     = (sign == 0) ? hy : -hy;
        const FVec3    n     = (sign == 0) ? FVec3 {0, 1, 0} : FVec3 {0, -1, 0};
        const uint32_t ct    = mesh.Push(FVec3 {0, y, 0}, n, FVec3 {1, 0, 0}, 0.5f, 0.5f, color);
        const uint32_t first = static_cast<uint32_t>(mesh.VertexCount());
        for (int ix = 0; ix <= kSegments; ++ix) {
            const float theta = static_cast<float>(ix) / static_cast<float>(kSegments) * 2.0f * kPi;
            mesh.Push(FVec3 {std::cos(theta) * r, y, std::sin(theta) * r}, n, FVec3 {1, 0, 0}, 0.0f, 0.0f, color);
        }
        for (int ix = 0; ix < kSegments; ++ix) {
            if (sign == 0) {
                mesh.Triangle(ct, first + static_cast<uint32_t>(ix) + 1, first + static_cast<uint32_t>(ix));
            } else {
                mesh.Triangle(ct, first + static_cast<uint32_t>(ix), first + static_cast<uint32_t>(ix) + 1);
            }
        }
    }
    return mesh;
}

// A capped cone: 24-segment lateral fan to the apex plus one fanned base.
[[nodiscard]] inline auto
    MakeCone(float radius = 0.5f, float height = 1.0f, FVec4 color = FVec4 {1.0f, 1.0f, 1.0f, 1.0f}) -> MeshData {
    constexpr int kSegments = 24;
    const float   r         = ClampExtent(radius);
    const float   h         = ClampExtent(height);
    const float   hy        = h * 0.5f;
    const PackedRGBA8 rgba  = Math::PackColor(color.x, color.y, color.z, color.w);

    const float slant = std::atan2(r, h);
    const float ny    = std::sin(slant);
    const float nr    = std::cos(slant);

    MeshData mesh;
    mesh.Reserve(static_cast<size_t>(kSegments + 2) * 2);

    const uint32_t apex = mesh.Push(FVec3 {0, hy, 0}, FVec3 {0, 1, 0}, FVec3 {1, 0, 0}, 0.5f, 1.0f, color);
    for (int ix = 0; ix <= kSegments; ++ix) {
        const float u     = static_cast<float>(ix) / static_cast<float>(kSegments);
        const float theta = u * 2.0f * kPi;
        const FVec3 dir {std::cos(theta), 0.0f, std::sin(theta)};
        const FVec3 n {dir.x * nr, ny, dir.z * nr};
        mesh.Push(FVec3 {dir.x * r, -hy, dir.z * r}, n, FVec3 {1, 0, 0}, u, 0.0f, color);
    }
    for (int ix = 0; ix < kSegments; ++ix) {
        mesh.Triangle(apex, static_cast<uint32_t>(ix + 2), static_cast<uint32_t>(ix + 1));
    }

    const uint32_t ct    = mesh.Push(FVec3 {0, -hy, 0}, FVec3 {0, -1, 0}, FVec3 {1, 0, 0}, 0.5f, 0.5f, color);
    const uint32_t first = static_cast<uint32_t>(mesh.VertexCount());
    for (int ix = 0; ix <= kSegments; ++ix) {
        const float theta = static_cast<float>(ix) / static_cast<float>(kSegments) * 2.0f * kPi;
        mesh.Push(FVec3 {std::cos(theta) * r, -hy, std::sin(theta) * r}, FVec3 {0, -1, 0}, FVec3 {1, 0, 0}, 0.0f, 0.0f, color);
    }
    for (int ix = 0; ix < kSegments; ++ix) {
        mesh.Triangle(ct, first + static_cast<uint32_t>(ix), first + static_cast<uint32_t>(ix) + 1);
    }
    return mesh;
}

} // namespace ZHLN::GeometryPrimitives
