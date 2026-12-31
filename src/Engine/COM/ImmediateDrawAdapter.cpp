// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Engine.hpp"

#include <Render/Context.hpp>
#include <Render/Features/TransientDraw.hpp>
#include <Zahlen/Core/Array.hpp>

#include <cmath>
#include <span>

namespace ZHLN::COM {

// ------------------------------------------------------------- IImmediateDraw
// Pure forwarding onto the render context: submissions land in the
// renderer's transient queues and are flushed by the next rendered frame.
// This adapter touches no ECS registry and no SceneData -- particle emitter
// submission left with the old IDebugDraw (emitters are ECS components now,
// extracted by the render system), and ribbons no longer resolve a camera
// here: the renderer extrudes them against the rendered view at flush time.

void Engine::AddLine(const FVec3& start, const FVec3& end, const FVec4& colorStart, const FVec4& colorEnd) noexcept {
    const LineSegment line {.start = start, .end = end, .colorStart = colorStart, .colorEnd = colorEnd};
    Device().AddLines(std::span<const LineSegment> {&line, 1});
}

void Engine::AddRibbon(Span<const FVec3> points, const FVec4& colorStart, const FVec4& colorEnd, float width) noexcept {
    if (points.size() != 0 && points.data() == nullptr) {
        if constexpr (isDev) {
            LogTo<LogSeverity::Warning>(m_logger.Get(), "Engine.ImmediateDraw", "AddRibbon skipped null point span.");
        }
        return;
    }
    if (points.size() < 2 || !std::isfinite(width) || width <= 0.0f) {
        return;
    }
    const std::span<const FVec3>        pts {points};
    const Renderer::TransientRibbon     ribbon {
        .points     = Array<FVec3> {pts.begin(), pts.end()},
        .colorStart = colorStart,
        .colorEnd   = colorEnd,
        .width      = width,
    };
    Device().AddRibbons(std::span<const Renderer::TransientRibbon> {&ribbon, 1});
}

void Engine::AddBillboards(TextureID texture, Span<const BillboardQuad> quads, bool additive) noexcept {
    if (quads.size() != 0 && quads.data() == nullptr) {
        if constexpr (isDev) {
            LogTo<LogSeverity::Warning>(m_logger.Get(), "Engine.ImmediateDraw", "AddBillboards skipped null quad span.");
        }
        return;
    }
    if (quads.size() != 0) {
        Device().AddBillboards(texture, std::span<const BillboardQuad>(quads), additive);
    }
}

void Engine::AddTriangles(Span<const VertexPosition> positions, Span<const VertexSurface> surfaces) noexcept {
    if ((positions.size() != 0 && positions.data() == nullptr) ||
        (surfaces.size() != 0 && surfaces.data() == nullptr)) {
        if constexpr (isDev) {
            LogTo<LogSeverity::Warning>(m_logger.Get(), "Engine.ImmediateDraw", "AddTriangles skipped null vertex span.");
        }
        return;
    }
    if (positions.size() != surfaces.size() || positions.size() % 3 != 0) {
        if constexpr (isDev) {
            LogTo<LogSeverity::Warning>(
                m_logger.Get(), "Engine.ImmediateDraw", "AddTriangles skipped invalid vertex counts ({}, {}).", positions.size(), surfaces.size()
            );
        }
        return;
    }
    if (positions.size() != 0) {
        Device().AddTriangles(std::span<const VertexPosition>(positions), std::span<const VertexSurface>(surfaces));
    }
}

} // namespace ZHLN::COM
