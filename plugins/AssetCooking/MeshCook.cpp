// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

// File: utils/zcook/Transform.cpp
#include <AssetCooking/MeshCook.hpp>
#include <Zahlen/Render/CookedFormats.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/Math/Math3D.hpp>
#include <AssetCooking/Meshlet.hpp>
#include <Zahlen/Render/Meshlet.hpp>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <print>
#include <unordered_map>

namespace {

struct RawLoopVertex {
    uint32_t v_idx;
    float    px, py, pz;
    float    nx, ny, nz;
    float    u, v;
    float    r, g, b, a;
    uint16_t joints[4];
    float    weights[4];

    bool operator==(const RawLoopVertex& o) const {
        if (v_idx != o.v_idx)
            return false;
        if (u != o.u || v != o.v)
            return false;
        if (nx != o.nx || ny != o.ny || nz != o.nz)
            return false;
        if (r != o.r || g != o.g || b != o.b || a != o.a)
            return false;
        return true;
    }
};

struct RawLoopVertexHash {
    size_t operator()(const RawLoopVertex& v) const {
        size_t h       = std::hash<uint32_t> {}(v.v_idx);
        auto   combine = [&](float val) {
            uint32_t bits = 0;
            std::memcpy(&bits, &val, 4);
            h ^= bits + 0x9e3779b9 + (h << 6) + (h >> 2);
        };
        combine(v.u);
        combine(v.v);
        combine(v.nx);
        combine(v.ny);
        combine(v.nz);
        return h;
    }
};

} // namespace

namespace ZHLN::AssetCooking {

CompiledMesh CompileMesh(const RawMeshInput& input) {
    CompiledMesh result;

    const std::span<const float> rawFloats = input.loopVertices;

    const bool hasSkin = input.skinned;
    result.isSkinned = hasSkin;
    size_t stride    = hasSkin ? 21 : 13;

    std::unordered_map<RawLoopVertex, uint32_t, RawLoopVertexHash> uniqueMap;
    std::vector<RawLoopVertex>                                     rawVerts;

    for (const auto& prim: input.primitives) {
        uint32_t startLoop = prim.vertexOffset;
        uint32_t loopCount = prim.vertexCount;

        MeshPrimitive outPrim;
        outPrim.materialId   = prim.materialId;
        outPrim.vertexOffset = static_cast<uint32_t>(result.indices.size() * sizeof(uint32_t));
        outPrim.vertexCount  = loopCount;

        for (uint32_t i = 0; i < loopCount; ++i) {
            size_t offset = (startLoop + i) * stride;
            if (offset + stride > rawFloats.size())
                break;

            RawLoopVertex rv {};
            rv.v_idx = static_cast<uint32_t>(rawFloats[offset + 0]);
            rv.px    = rawFloats[offset + 1];
            rv.py    = rawFloats[offset + 2];
            rv.pz    = rawFloats[offset + 3];
            rv.nx    = rawFloats[offset + 4];
            rv.ny    = rawFloats[offset + 5];
            rv.nz    = rawFloats[offset + 6];
            rv.u     = rawFloats[offset + 7];
            rv.v     = rawFloats[offset + 8];
            rv.r     = rawFloats[offset + 9];
            rv.g     = rawFloats[offset + 10];
            rv.b     = rawFloats[offset + 11];
            rv.a     = rawFloats[offset + 12];

            if (hasSkin) {
                rv.joints[0]  = static_cast<uint16_t>(rawFloats[offset + 13]);
                rv.joints[1]  = static_cast<uint16_t>(rawFloats[offset + 14]);
                rv.joints[2]  = static_cast<uint16_t>(rawFloats[offset + 15]);
                rv.joints[3]  = static_cast<uint16_t>(rawFloats[offset + 16]);
                rv.weights[0] = rawFloats[offset + 17];
                rv.weights[1] = rawFloats[offset + 18];
                rv.weights[2] = rawFloats[offset + 19];
                rv.weights[3] = rawFloats[offset + 20];
            } else {
                rv.joints[0] = rv.joints[1] = rv.joints[2] = rv.joints[3] = 0;
                rv.weights[0] = rv.weights[1] = rv.weights[2] = rv.weights[3] = 0.0f;
            }

            auto it = uniqueMap.find(rv);
            if (it != uniqueMap.end()) {
                result.indices.push_back(it->second);
            } else {
                auto newIdx   = static_cast<uint32_t>(rawVerts.size());
                uniqueMap[rv] = newIdx;
                result.indices.push_back(newIdx);
                rawVerts.push_back(rv);
                result.originalVertexIndices.push_back(rv.v_idx);
            }
        }
        result.primitives.push_back(outPrim);
    }

    auto tangents = std::vector(rawVerts.size(), FVec3::Zero());
    auto bitangents = std::vector(rawVerts.size(), FVec3::Zero());

    for (size_t i = 0; i + 2 < result.indices.size(); i += 3) {
        uint32_t i0 = result.indices[i + 0];
        uint32_t i1 = result.indices[i + 1];
        uint32_t i2 = result.indices[i + 2];

        if (i0 >= rawVerts.size() || i1 >= rawVerts.size() || i2 >= rawVerts.size())
            continue;

        auto& v0 = rawVerts[i0];
        auto& v1 = rawVerts[i1];
        auto& v2 = rawVerts[i2];

        FVec3 p0{v0.px, v0.py, v0.pz};
        FVec3 p1{v1.px, v1.py, v1.pz};
        FVec3 p2{v2.px, v2.py, v2.pz};

        const auto e1 = p1 - p0;
        const auto e2 = p2 - p0;

        float du1 = v1.u - v0.u;
        float dv1 = v1.v - v0.v;
        float du2 = v2.u - v0.u;
        float dv2 = v2.v - v0.v;

        float det = du1 * dv2 - dv1 * du2;
        float r   = (det != 0.0f) ? 1.0f / det : 0.0f;

        const auto t = (e1 * dv2 - e2 * dv1) * r;
        const auto b = (e2 * du1 - e1 * du2) * r;

        tangents[i0] += t;
        tangents[i1] += t;
        tangents[i2] += t;
        bitangents[i0] += b;
        bitangents[i1] += b;
        bitangents[i2] += b;
    }

    result.positions.resize(rawVerts.size());
    result.tangentFrames.resize(rawVerts.size());
    result.surfaces.resize(rawVerts.size());
    if (hasSkin) {
        result.skins.resize(rawVerts.size());
    }

    for (size_t i = 0; i < rawVerts.size(); ++i) {
        auto& rv = rawVerts[i];

        // 1. Pack Positions
        result.positions[i] = {.position = {rv.px, rv.py, rv.pz}};

        // 2. Compute and pack the tangent frame and surface streams
        FVec3 n{rv.nx, rv.ny, rv.nz};
        const auto t = tangents[i];
        FVec3 tangentVec;
        float     sign = 1.0f;

        if (t.LengthSquared() > 1e-6f) {
            tangentVec = (t - n * Dot(n, t)).Normalized();
            sign       = Dot(Cross(n, t), bitangents[i]) < 0.0f ? -1.0f : 1.0f;
        } else {
            FVec3 absN{std::abs(n.x), std::abs(n.y), std::abs(n.z)};
            FVec3 fallbackT = (absN.x < 0.999f) ? FVec3{1.0f, 0.0f, 0.0f} : FVec3{0.0f, 1.0f, 0.0f};
            tangentVec          = (fallbackT - n * Dot(n, fallbackT)).Normalized();
        }

        result.tangentFrames[i] = {
            .normal = Math::PackNormal(rv.nx, rv.ny, rv.nz), .tangent = Math::PackNormal(tangentVec.x, tangentVec.y, tangentVec.z, sign)
        };
        result.surfaces[i] = {.uv = Math::PackUV(rv.u, rv.v), .color = Math::PackColor(rv.r, rv.g, rv.b, rv.a)};

        // 3. Pack Joints and Weights (using UNORM8 compression)
        if (hasSkin) {
            result.skins[i] = {
                .joints  = {rv.joints[0], rv.joints[1], rv.joints[2], rv.joints[3]},
                .weights = Math::PackColor(rv.weights[0], rv.weights[1], rv.weights[2], rv.weights[3])
            };
        }

        // 4. Update Bounding Box
        result.minB[0] = std::min(result.minB[0], rv.px);
        result.minB[1] = std::min(result.minB[1], rv.py);
        result.minB[2] = std::min(result.minB[2], rv.pz);
        result.maxB[0] = std::max(result.maxB[0], rv.px);
        result.maxB[1] = std::max(result.maxB[1], rv.py);
        result.maxB[2] = std::max(result.maxB[2], rv.pz);
    }

    // 5. Meshletize for VK_EXT_mesh_shader. The raw position/frame/surface/index
    // streams above are still written to the .zmesh verbatim: the BLAS builder
    // and the legacy vertex pipeline consume them unchanged, meshlets are only
    // an additional index view over the same vertex pool.
    result.meshlets = BuildMeshlets(result.indices, result.positions);
    if (result.meshlets.Empty() && !result.indices.empty()) {
        std::println(stderr, "[AssetCooking] WARNING: meshlet generation produced no clusters for this mesh.");
    }

    return result;
}

namespace {

template <typename T>
void AppendPod(std::vector<std::byte>& out, const T& value) {
    const auto* first = reinterpret_cast<const std::byte*>(&value);
    out.insert(out.end(), first, first + sizeof(T));
}

template <typename T>
void AppendSpan(std::vector<std::byte>& out, std::span<const T> values) {
    if (values.empty()) return;
    const auto* first = reinterpret_cast<const std::byte*>(values.data());
    out.insert(out.end(), first, first + values.size_bytes());
}

} // namespace

auto SerializeCookedMesh(const CompiledMesh& compiled) -> std::vector<std::byte> {
    CookedMeshHeader meshHeader {};
    meshHeader.magic   = 0x3048534D;
    meshHeader.version = 8; // Version 8: serialize logical Render::Meshlet records (60B) instead of GPU wire structs

    if (compiled.positions.empty()) {
        meshHeader.boundingBoxMin[0] = meshHeader.boundingBoxMin[1] = meshHeader.boundingBoxMax[0] = meshHeader.boundingBoxMax[1] =
            meshHeader.boundingBoxMax[2]                                                           = 0.0f;
        meshHeader.vertexCount = meshHeader.indexCount = 0;
        meshHeader.hasSkin                             = 0;
    } else {
        meshHeader.boundingBoxMin[0] = compiled.minB[0];
        meshHeader.boundingBoxMin[1] = compiled.minB[1];
        meshHeader.boundingBoxMin[2] = compiled.minB[2];
        meshHeader.boundingBoxMax[0] = compiled.maxB[0];
        meshHeader.boundingBoxMax[1] = compiled.maxB[1];
        meshHeader.boundingBoxMax[2] = compiled.maxB[2];
        meshHeader.vertexCount       = static_cast<uint32_t>(compiled.positions.size());
        meshHeader.indexCount        = static_cast<uint32_t>(compiled.indices.size());
        meshHeader.hasSkin           = compiled.isSkinned ? 1 : 0;
    }

    meshHeader.meshletCount        = static_cast<uint32_t>(compiled.meshlets.meshlets.size());
    meshHeader.meshletVertexCount  = static_cast<uint32_t>(compiled.meshlets.vertices.size());
    meshHeader.meshletTriByteCount = static_cast<uint32_t>(compiled.meshlets.triangles.size());

    std::vector<std::byte> out;
    AppendPod(out, meshHeader);
    AppendSpan<VertexPosition>(out, compiled.positions);
    AppendSpan<VertexTangentFrame>(out, compiled.tangentFrames);
    AppendSpan<VertexSurface>(out, compiled.surfaces);
    if (compiled.isSkinned) {
        AppendSpan<VertexSkin>(out, compiled.skins);
    }
    AppendSpan<uint32_t>(out, compiled.indices);
    if (!compiled.meshlets.Empty()) {
        AppendSpan<Render::Meshlet>(out, compiled.meshlets.meshlets);
        AppendSpan<uint32_t>(out, compiled.meshlets.vertices);
        AppendSpan<uint8_t>(out, compiled.meshlets.triangles);
    }
    return out;
}

auto CookMesh(const RawMeshInput& input) -> std::expected<std::vector<std::byte>, CookError> {
    const size_t stride = input.skinned ? 21 : 13;
    if (!input.loopVertices.empty() && input.loopVertices.size() % stride != 0) {
        return std::unexpected(CookError::InvalidInput);
    }
    for (const auto& prim: input.primitives) {
        if (static_cast<size_t>(prim.vertexOffset) + prim.vertexCount > input.loopVertices.size() / stride) {
            return std::unexpected(CookError::InvalidInput);
        }
    }
    return SerializeCookedMesh(CompileMesh(input));
}

} // namespace ZHLN::AssetCooking
