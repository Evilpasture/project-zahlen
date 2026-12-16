// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "TerrainGeometry.hpp"

#include <Zahlen/Core/Hash.hpp>
#include <Zahlen/Math/Math3D.hpp>
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstring>

namespace ZHLN::Terrain {
namespace {

constexpr uint32_t kMinSamples = 2;
constexpr uint32_t kMaxSamples = 2048;

[[nodiscard]] bool ValidGrid(uint32_t samples, float worldSize) noexcept {
    return samples >= kMinSamples && samples <= kMaxSamples && std::isfinite(worldSize) && worldSize > 0.0f;
}

void HashBytes(uint64_t& hash, const void* data, size_t size) noexcept {
    const auto* bytes = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < size; ++i) {
        hash ^= bytes[i];
        hash *= kFnvPrime64;
    }
}

[[nodiscard]] float CanonicalFloat(float v) noexcept {
    return v == 0.0f ? 0.0f : v;
}

[[nodiscard]] uint32_t FloatBits(float v) noexcept {
    return std::bit_cast<uint32_t>(CanonicalFloat(v));
}

[[nodiscard]] float ValueNoise2D(float x, float y) noexcept {
    const float ix = std::floor(x);
    const float iy = std::floor(y);
    const float fx = x - ix;
    const float fy = y - iy;
    const float ux = fx * fx * fx * (fx * (fx * 6.0f - 15.0f) + 10.0f);
    const float uy = fy * fy * fy * (fy * (fy * 6.0f - 15.0f) + 10.0f);
    return Math::Lerp(
        Math::Lerp(Math::Hash(ix, iy), Math::Hash(ix + 1.0f, iy), ux),
        Math::Lerp(Math::Hash(ix, iy + 1.0f), Math::Hash(ix + 1.0f, iy + 1.0f), ux),
        uy
    );
}

[[nodiscard]] float EvalProceduralHeight(Type type, float maxHeight, float x, float z) noexcept {
    if (type == Type::Snow) {
        const float tx    = x * 0.012f;
        const float tz    = z * 0.012f;
        const float warpX = ValueNoise2D(tx + 1.2f, tz + 3.4f);
        const float warpZ = ValueNoise2D(tx + 5.6f, tz + 7.8f);
        float       val   = 0.0f;
        float       amp   = 0.5f;
        float       wx    = tx + warpX * 0.7f;
        float       wz    = tz + warpZ * 0.7f;
        for (int i = 0; i < 5; ++i) {
            val += amp * ValueNoise2D(wx, wz);
            wx *= 2.05f;
            wz *= 2.05f;
            amp *= 0.48f;
        }
        float ridge = 1.0f - std::abs(ValueNoise2D(tx * 2.2f, tz * 2.2f) * 2.0f - 1.0f);
        ridge *= ridge;
        const float clamped = std::max(val, 0.0f);
        return (std::pow(clamped, 1.2f) * 0.75f + ridge * 0.25f) * maxHeight;
    }

    float val  = 0.0f;
    float amp  = 0.5f;
    float tx   = x * (type == Type::Desert ? 0.01f : 0.015f);
    float tz   = z * (type == Type::Desert ? 0.02f : 0.015f);
    for (int i = 0; i < 4; ++i) {
        val += amp * ValueNoise2D(tx, tz);
        tx *= 2.1f;
        tz *= 2.15f;
        amp *= 0.45f;
    }
    const float clamped = std::max(val, 0.0f);
    return std::pow(clamped, type == Type::Desert ? 1.15f : 1.4f) * maxHeight;
}

[[nodiscard]] PackedRGBA8 EvalProceduralColor(Type type, float maxHeight, float y, FVec3 normal) noexcept {
    const float slope = normal.y;
    const float normY = maxHeight > 0.0f ? (y / maxHeight) : 0.0f;

    if (type == Type::Snow) {
        if (slope < 0.60f) return Math::PackColor(0.22f, 0.25f, 0.30f, 1.0f);
        if (slope < 0.72f) {
            const float t = (slope - 0.60f) / 0.12f;
            return Math::PackColor(
                0.22f + t * (0.88f - 0.22f),
                0.25f + t * (0.93f - 0.25f),
                0.30f + t * (0.98f - 0.30f),
                1.0f
            );
        }
        if (normY > 0.70f) return Math::PackColor(0.97f, 0.98f, 1.00f, 1.0f);
        if (normY < 0.15f) return Math::PackColor(0.75f, 0.88f, 0.96f, 1.0f);
        const float snowVar = 0.90f + 0.06f * std::sin(y * 0.4f);
        return Math::PackColor(snowVar * 0.95f, snowVar * 0.98f, snowVar, 1.0f);
    }

    if (type == Type::Desert) {
        if (slope < 0.68f) return Math::PackColor(0.48f, 0.36f, 0.24f, 1.0f);
        const float duneVar = 0.82f + 0.08f * std::sin(y * 0.6f);
        return Math::PackColor(duneVar, duneVar * 0.80f, duneVar * 0.54f, 1.0f);
    }

    if (slope < 0.65f) return Math::PackColor(0.35f, 0.32f, 0.29f, 1.0f);
    if (normY > 0.75f) return Math::PackColor(0.95f, 0.95f, 0.98f, 1.0f);
    if (normY < 0.12f) return Math::PackColor(0.72f, 0.64f, 0.48f, 1.0f);
    const float greenVar = 0.4f + 0.12f * std::sin(y * 0.5f);
    return Math::PackColor(0.12f, greenVar, 0.08f, 1.0f);
}

template <typename NormalFn, typename ColorFn>
void BuildMeshStreams(
    uint32_t samples,
    float worldSize,
    std::span<const float> heights,
    NormalFn&& getNormal,
    ColorFn&& getColor,
    std::vector<VertexPosition>& positions,
    std::vector<VertexTangentFrame>& frames,
    std::vector<VertexSurface>& surfaces
) {
    const int    sampleCount = static_cast<int>(samples);
    const float  halfSize    = worldSize * 0.5f;
    const float  step        = worldSize / static_cast<float>(sampleCount - 1);
    const float  invSpan     = 1.0f / static_cast<float>(sampleCount - 1);
    const size_t quadCount   = static_cast<size_t>(sampleCount - 1) * static_cast<size_t>(sampleCount - 1);
    positions.reserve(quadCount * 6);
    frames.reserve(quadCount * 6);
    surfaces.reserve(quadCount * 6);

    const Packed1010102 tangent = Math::PackNormal(1.0f, 0.0f, 0.0f, 1.0f);
    const auto          emit    = [&](int gx, int gz) {
        const size_t idx = static_cast<size_t>(gx) + static_cast<size_t>(gz) * static_cast<size_t>(sampleCount);
        const float  px  = -halfSize + static_cast<float>(gx) * step;
        const float  py  = heights[idx];
        const float  pz  = -halfSize + static_cast<float>(gz) * step;
        const FVec3  n   = getNormal(gx, gz);
        positions.push_back(VertexPosition {{px, py, pz}});
        frames.push_back(VertexTangentFrame {.normal = Math::PackNormal(n.x, n.y, n.z), .tangent = tangent});
        surfaces.push_back(VertexSurface {
            .uv    = Math::PackUV(static_cast<float>(gx) * invSpan, static_cast<float>(gz) * invSpan),
            .color = getColor(idx, py, n),
        });
    };

    for (int z = 0; z < sampleCount - 1; ++z) {
        for (int x = 0; x < sampleCount - 1; ++x) {
            emit(x, z);
            emit(x, z + 1);
            emit(x + 1, z);
            emit(x + 1, z);
            emit(x, z + 1);
            emit(x + 1, z + 1);
        }
    }
}

} // namespace

auto FromHeights(
    uint32_t sampleCount,
    float worldSize,
    std::span<const float> heights,
    std::span<const float> colorsRGBA
) -> std::expected<Geometry, COM::Error> {
    if (!ValidGrid(sampleCount, worldSize) ||
        heights.size() != static_cast<size_t>(sampleCount) * static_cast<size_t>(sampleCount) ||
        (!colorsRGBA.empty() && colorsRGBA.size() != heights.size() * 4) ||
        !std::ranges::all_of(heights, [](float v) { return std::isfinite(v); }) ||
        !std::ranges::all_of(colorsRGBA, [](float v) { return std::isfinite(v); })) {
        return std::unexpected(COM::Error::InvalidArgument);
    }

    const int   n    = static_cast<int>(sampleCount);
    const float step = worldSize / static_cast<float>(n - 1);
    const auto  at   = [&](int x, int z) -> float {
        const size_t cx = static_cast<size_t>(std::clamp(x, 0, n - 1));
        const size_t cz = static_cast<size_t>(std::clamp(z, 0, n - 1));
        return heights[cx + cz * static_cast<size_t>(n)];
    };
    const auto getNormal = [&](int x, int z) -> FVec3 {
        return FVec3 {at(x - 1, z) - at(x + 1, z), 2.0f * step, at(x, z - 1) - at(x, z + 1)}.Normalized();
    };
    const auto getColor = [&](size_t idx, float, FVec3) -> PackedRGBA8 {
        if (colorsRGBA.empty()) return Math::PackColor(0.8f, 0.8f, 0.8f, 1.0f);
        const size_t base = idx * 4;
        return Math::PackColor(colorsRGBA[base], colorsRGBA[base + 1], colorsRGBA[base + 2], colorsRGBA[base + 3]);
    };

    Geometry out {
        .sampleCount = sampleCount,
        .worldSize   = worldSize,
        .heights     = {heights.begin(), heights.end()},
    };
    BuildMeshStreams(sampleCount, worldSize, out.heights, getNormal, getColor, out.positions, out.frames, out.surfaces);
    return out;
}

auto Generate(const GenerateInfo& info) -> std::expected<Geometry, COM::Error> {
    if (!ValidGrid(info.sampleCount, info.worldSize) ||
        !std::isfinite(info.maxHeight) || info.maxHeight <= 0.0f ||
        (info.type != Type::Default && info.type != Type::Snow && info.type != Type::Desert)) {
        return std::unexpected(COM::Error::InvalidArgument);
    }

    const int          n        = static_cast<int>(info.sampleCount);
    const float        halfSize = info.worldSize * 0.5f;
    const float        step     = info.worldSize / static_cast<float>(n - 1);
    std::vector<float> heights(static_cast<size_t>(n) * static_cast<size_t>(n));
    for (int z = 0; z < n; ++z) {
        for (int x = 0; x < n; ++x) {
            const float px = -halfSize + static_cast<float>(x) * step;
            const float pz = -halfSize + static_cast<float>(z) * step;
            heights[static_cast<size_t>(x) + static_cast<size_t>(z) * static_cast<size_t>(n)] =
                EvalProceduralHeight(info.type, info.maxHeight, px, pz);
        }
    }

    Geometry out {
        .sampleCount = info.sampleCount,
        .worldSize   = info.worldSize,
        .heights     = std::move(heights),
    };

    const auto getNormal = [&](int x, int z) -> FVec3 {
        const float px = -halfSize + static_cast<float>(x) * step;
        const float pz = -halfSize + static_cast<float>(z) * step;
        const auto  at = [&](int gx, int gz, float ox, float oz) -> float {
            if (gx >= 0 && gx < n && gz >= 0 && gz < n) {
                return out.heights[static_cast<size_t>(gx) + static_cast<size_t>(gz) * static_cast<size_t>(n)];
            }
            return EvalProceduralHeight(info.type, info.maxHeight, ox, oz);
        };
        const float hL = at(x - 1, z, px - step, pz);
        const float hR = at(x + 1, z, px + step, pz);
        const float hD = at(x, z - 1, px, pz - step);
        const float hU = at(x, z + 1, px, pz + step);
        return FVec3 {hL - hR, 2.0f * step, hD - hU}.Normalized();
    };
    const auto getColor = [&](size_t, float y, FVec3 normal) -> PackedRGBA8 {
        return EvalProceduralColor(info.type, info.maxHeight, y, normal);
    };

    BuildMeshStreams(info.sampleCount, info.worldSize, out.heights, getNormal, getColor, out.positions, out.frames, out.surfaces);
    return out;
}

auto SampleHeight(const Geometry& geometry, float localX, float localZ) noexcept -> float {
    if (!ValidGrid(geometry.sampleCount, geometry.worldSize) ||
        geometry.heights.size() != static_cast<size_t>(geometry.sampleCount) * static_cast<size_t>(geometry.sampleCount) ||
        !std::isfinite(localX) || !std::isfinite(localZ)) {
        return 0.0f;
    }
    const float    halfSize = geometry.worldSize * 0.5f;
    const float    maxIdx   = static_cast<float>(geometry.sampleCount - 1);
    const float    u        = std::clamp((localX + halfSize) / geometry.worldSize, 0.0f, 1.0f) * maxIdx;
    const float    v        = std::clamp((localZ + halfSize) / geometry.worldSize, 0.0f, 1.0f) * maxIdx;
    const uint32_t x0       = static_cast<uint32_t>(std::floor(u));
    const uint32_t z0       = static_cast<uint32_t>(std::floor(v));
    const uint32_t x1       = std::min(x0 + 1, geometry.sampleCount - 1);
    const uint32_t z1       = std::min(z0 + 1, geometry.sampleCount - 1);
    const float    tx       = u - static_cast<float>(x0);
    const float    tz       = v - static_cast<float>(z0);
    const size_t   stride   = geometry.sampleCount;
    const float    h00      = geometry.heights[x0 + z0 * stride];
    const float    h10      = geometry.heights[x1 + z0 * stride];
    const float    h01      = geometry.heights[x0 + z1 * stride];
    const float    h11      = geometry.heights[x1 + z1 * stride];
    return Math::Lerp(Math::Lerp(h00, h10, tx), Math::Lerp(h01, h11, tx), tz);
}

auto ContentKey(const Geometry& geometry, bool buildBLAS) noexcept -> CachedMeshID {
    uint64_t       hash      = Hash64("ZHLN::Terrain::Geometry::v1");
    const uint32_t worldBits = FloatBits(geometry.worldSize);
    const uint8_t  blasByte  = buildBLAS ? 1u : 0u;
    const uint64_t vertCount = static_cast<uint64_t>(geometry.positions.size());
    HashBytes(hash, &geometry.sampleCount, sizeof(geometry.sampleCount));
    HashBytes(hash, &worldBits, sizeof(worldBits));
    HashBytes(hash, &blasByte, sizeof(blasByte));
    HashBytes(hash, &vertCount, sizeof(vertCount));
    for (const VertexPosition& p: geometry.positions) {
        const uint32_t bits[3] = {FloatBits(p.position[0]), FloatBits(p.position[1]), FloatBits(p.position[2])};
        HashBytes(hash, bits, sizeof(bits));
    }
    if (!geometry.frames.empty()) {
        HashBytes(hash, geometry.frames.data(), geometry.frames.size() * sizeof(VertexTangentFrame));
    }
    if (!geometry.surfaces.empty()) {
        HashBytes(hash, geometry.surfaces.data(), geometry.surfaces.size() * sizeof(VertexSurface));
    }
    return CachedMeshID {hash == 0 ? 1ull : hash};
}

} // namespace ZHLN::Terrain
