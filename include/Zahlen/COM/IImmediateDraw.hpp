// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <Zahlen/COM/Types.hpp>
#include <Zahlen/Core/COM/IObject.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <Zahlen/Render/ImmediateDrawTypes.hpp>
#include <Zahlen/Render/Vertex.hpp>

namespace ZHLN {

static_assert(std::is_standard_layout_v<BillboardQuad> && std::is_trivially_copyable_v<BillboardQuad>);

// Append-only transient geometry: submissions are copied into the renderer's
// per-frame draw queues during the call and flushed by the next rendered
// frame; the renderer clears the queues itself at frame end, so there is no
// Clear verb. Every verb appends order-independent geometry, which is what
// makes parallel submitters trivially mergeable. Span storage need only live
// through the call; no caller allocations are kept.
struct IImmediateDraw : COM::IObject {
    virtual void AddLine(const FVec3& start, const FVec3& end,
                         const FVec4& colorStart, const FVec4& colorEnd) noexcept = 0;
    // Queues a camera-facing ribbon along the polyline `points`; the renderer
    // extrudes it against the rendered view's camera position at flush time,
    // with linearly interpolated vertex colors from `colorStart`
    // (points.front) to `colorEnd` (points.back). Fewer than 2 points or
    // non-positive/non-finite widths are a no-op.
    virtual void AddRibbon(COM::Span<const FVec3> points,
                           const FVec4& colorStart, const FVec4& colorEnd,
                           float width) noexcept = 0;
    virtual void AddBillboards(TextureID texture, COM::Span<const BillboardQuad> quads,
                               bool additive) noexcept = 0;
    virtual void AddTriangles(COM::Span<const VertexPosition> positions,
                              COM::Span<const VertexSurface> surfaces) noexcept = 0;

    void AddLine(const FVec3& start, const FVec3& end, const FVec4& color) noexcept {
        AddLine(start, end, color, color);
    }
    void AddRibbon(COM::Span<const FVec3> points, const FVec4& color, float width) noexcept {
        AddRibbon(points, color, color, width);
    }
protected:
    ~IImmediateDraw() = default;
};

static_assert(COM::AuditInterfaceABI<IImmediateDraw>(), "IImmediateDraw violates the COM ABI rules.");

} // namespace ZHLN
