// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Engine.hpp"

#include <ECS/ECS.hpp>
#include <Engine/System/PrimaryCamera.hpp>
#include <Render/SceneData.hpp>
#include <Zahlen/Math/Math3D.hpp>

#include <cmath>
#include <cstddef>
#include <limits>
#include <optional>
#include <span>

namespace ZHLN::COM {

namespace {

[[nodiscard]] auto IsFiniteVec3(const FVec3& v) noexcept -> bool {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

[[nodiscard]] auto MakeVertexPos(const FVec3& v) noexcept -> VertexPosition {
    return VertexPosition {.position = {v.x, v.y, v.z}};
}

} // namespace

// ------------------------------------------------------------- IDebugDraw
void Engine::AddLine(const FVec3& start, const FVec3& end, const FVec4& colorStart, const FVec4& colorEnd) noexcept {
    m_engine->Scene().AddLine(start, end, colorStart, colorEnd);
}

void Engine::AddRibbon(Span<const FVec3> points, const FVec4& colorStart, const FVec4& colorEnd, float width) noexcept {
    if (points.size() != 0 && points.data() == nullptr) {
        if constexpr (isDev) {
            LogTo<LogSeverity::Warning>(m_logger.Get(), "Engine.DebugDraw", "AddRibbon skipped null point span.");
        }
        return;
    }
    if (points.size() < 2 || !std::isfinite(width) || width <= 0.0f) {
        return;
    }

    constexpr float kEpsSq    = 1e-12f;
    const float     halfWidth = width * 0.5f;
    const size_t    count     = points.size();
    auto&           scene     = m_engine->Scene();
    if (count - 1 > (std::numeric_limits<size_t>::max() - scene.debugTriPositions.size()) / 6) {
        return;
    }
    const size_t maxVerts = (count - 1) * 6;

    std::optional<FVec3> cameraPos;
    if (const auto primary = ResolvePrimaryCamera(m_engine->Registry()); primary && IsFiniteVec3(primary->component->position)) {
        cameraPos = primary->component->position;
    }

    scene.debugTriPositions.reserve(scene.debugTriPositions.size() + maxVerts);
    scene.debugTriSurfaces.reserve(scene.debugTriSurfaces.size() + maxVerts);

    auto computeTangent = [&](size_t i) noexcept -> std::optional<FVec3> {
        const FVec3& p = points.data()[i];
        FVec3        accum {0.0f, 0.0f, 0.0f};
        bool         hasPrevSeg = false;
        bool         hasNextSeg = false;
        FVec3        nextUnit {0.0f, 0.0f, 0.0f};
        for (size_t j = i; j > 0; --j) {
            const FVec3& q = points.data()[j - 1];
            if (!IsFiniteVec3(q)) {
                break;
            }
            const FVec3 d = p - q;
            if (d.LengthSquared() > kEpsSq) {
                accum      = accum + d.Normalized();
                hasPrevSeg = true;
                break;
            }
        }
        for (size_t j = i + 1; j < count; ++j) {
            const FVec3& q = points.data()[j];
            if (!IsFiniteVec3(q)) {
                break;
            }
            const FVec3 d = q - p;
            if (d.LengthSquared() > kEpsSq) {
                nextUnit   = d.Normalized();
                accum      = accum + nextUnit;
                hasNextSeg = true;
                break;
            }
        }
        if (!hasPrevSeg && !hasNextSeg) {
            return std::nullopt;
        }
        if (accum.LengthSquared() > kEpsSq) {
            return accum.Normalized();
        }
        return hasNextSeg ? std::optional<FVec3>(nextUnit) : std::nullopt;
    };

    const float invSpan   = 1.0f / static_cast<float>(count - 1);
    bool        hasPrev   = false;
    FVec3       prevPoint {0.0f, 0.0f, 0.0f};
    FVec3       prevSide {0.0f, 0.0f, 0.0f};
    VertexPosition prevLeft {};
    VertexPosition prevRight {};
    VertexSurface  prevSurfLeft {};
    VertexSurface  prevSurfRight {};

    for (size_t i = 0; i < count; ++i) {
        const FVec3& p = points.data()[i];
        if (!IsFiniteVec3(p)) {
            hasPrev = false;
            continue;
        }
        if (hasPrev && (p - prevPoint).LengthSquared() <= kEpsSq) {
            continue;
        }
        const auto tangent = computeTangent(i);
        if (!tangent) {
            hasPrev = false;
            continue;
        }

        FVec3 side {0.0f, 0.0f, 0.0f};
        bool  hasSide = false;
        if (cameraPos) {
            const FVec3 candidate = Cross(*tangent, *cameraPos - p);
            if (candidate.LengthSquared() > kEpsSq) {
                side    = candidate.Normalized();
                hasSide = true;
            }
        }
        if (!hasSide) {
            const FVec3 upCross = Cross(*tangent, FVec3 {0.0f, 1.0f, 0.0f});
            side = (upCross.LengthSquared() > kEpsSq ? upCross : Cross(*tangent, FVec3 {1.0f, 0.0f, 0.0f})).Normalized();
        }
        if (hasPrev && Dot(side, prevSide) < 0.0f) {
            side = FVec3 {-side.x, -side.y, -side.z};
        }

        const float       t = static_cast<float>(i) * invSpan;
        const PackedRGBA8 color = Math::PackColor(
            colorStart.x + (colorEnd.x - colorStart.x) * t,
            colorStart.y + (colorEnd.y - colorStart.y) * t,
            colorStart.z + (colorEnd.z - colorStart.z) * t,
            colorStart.w + (colorEnd.w - colorStart.w) * t
        );
        const FVec3          offset = side * halfWidth;
        const VertexPosition currLeft  = MakeVertexPos(p - offset);
        const VertexPosition currRight = MakeVertexPos(p + offset);
        const VertexSurface  currSurfLeft {.uv = Math::PackUV(t, 0.0f), .color = color, .uv1 = {}};
        const VertexSurface  currSurfRight {.uv = Math::PackUV(t, 1.0f), .color = color, .uv1 = {}};

        if (hasPrev) {
            scene.debugTriPositions.push_back(prevLeft);
            scene.debugTriPositions.push_back(prevRight);
            scene.debugTriPositions.push_back(currRight);
            scene.debugTriPositions.push_back(prevLeft);
            scene.debugTriPositions.push_back(currRight);
            scene.debugTriPositions.push_back(currLeft);

            scene.debugTriSurfaces.push_back(prevSurfLeft);
            scene.debugTriSurfaces.push_back(prevSurfRight);
            scene.debugTriSurfaces.push_back(currSurfRight);
            scene.debugTriSurfaces.push_back(prevSurfLeft);
            scene.debugTriSurfaces.push_back(currSurfRight);
            scene.debugTriSurfaces.push_back(currSurfLeft);
        }

        prevPoint     = p;
        prevSide      = side;
        prevLeft      = currLeft;
        prevRight     = currRight;
        prevSurfLeft  = currSurfLeft;
        prevSurfRight = currSurfRight;
        hasPrev       = true;
    }
}

void Engine::AddBillboards(TextureID texture, Span<const BillboardQuad> quads, bool additive) noexcept {
    if (quads.size() != 0 && quads.data() == nullptr) {
        if constexpr (isDev) {
            LogTo<LogSeverity::Warning>(m_logger.Get(), "Engine.DebugDraw", "AddBillboards skipped null quad span.");
        }
        return;
    }
    if (quads.size() != 0) m_engine->Scene().AddBillboards(texture, std::span<const BillboardQuad>(quads), additive);
}

void Engine::AddDebugTriangles(Span<const VertexPosition> positions,
 Span<const VertexSurface> surfaces) noexcept {
    if ((positions.size() != 0 && positions.data() == nullptr) ||
        (surfaces.size() != 0 && surfaces.data() == nullptr)) {
        if constexpr (isDev) {
            LogTo<LogSeverity::Warning>(m_logger.Get(), "Engine.DebugDraw", "AddDebugTriangles skipped null vertex span.");
        }
        return;
    }
    if (positions.size() != surfaces.size() || positions.size() % 3 != 0) {
        if constexpr (isDev) {
            LogTo<LogSeverity::Warning>(
                m_logger.Get(), "Engine.DebugDraw", "AddDebugTriangles skipped invalid vertex counts ({}, {}).", positions.size(), surfaces.size()
            );
        }
        return;
    }
    if (positions.size() != 0) m_engine->Scene().AddDebugTriangles(std::span<const VertexPosition>(positions),
                                                                 std::span<const VertexSurface>(surfaces));
}

void Engine::SubmitParticles(const ChainInNode* chain) noexcept {
    if (chain == nullptr) {
        return;
    }
    std::optional<ParticleEmitterSubmission> submission;
    const auto valid = DispatchInChain<ParticleEmitterSubmission>(chain, [&](const auto& value) -> Result<void> {
        submission = value;
        return Success;
    });
    if (!valid.HasValue() || !submission || submission->emitterId == 0 || submission->maxParticles == 0) {
        return;
    }
    m_engine->Scene().particleEmitters.push_back(*submission);
}

void Engine::SubmitMeshParticles(const ChainInNode* chain) noexcept {
    if (chain == nullptr) {
        return;
    }
    std::optional<MeshParticleEmitterSubmission> submission;
    const auto valid = DispatchInChain<MeshParticleEmitterSubmission>(chain, [&](const auto& value) -> Result<void> {
        submission = value;
        return Success;
    });
    if (!valid.HasValue() || !submission || submission->emitterId == 0 || submission->maxParticles == 0) {
        return;
    }
    m_engine->Scene().meshParticleEmitters.push_back(*submission);
}

void Engine::Clear() noexcept { m_engine->Scene().Clear(); }

} // namespace ZHLN::COM
