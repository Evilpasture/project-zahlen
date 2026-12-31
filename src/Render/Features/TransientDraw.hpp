// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// The renderer's transient submission queues: everything a host (or an
// internal producer) hands the renderer during a frame, consumed by the next
// RenderScene/DispatchSimulations flush and cleared at EndFrame/AbortFrame.
// Lines, ribbons (extruded against the rendered view at flush), billboards,
// immediate triangles, and particle emitter submissions. Distinct from
// FrameExecution's persistent GPU emitter storage, which outlives individual
// submissions and is evicted by idleness, never by clearing these queues.
#include <Zahlen/Core/Array.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/Math/Vec4.hpp>
#include <Zahlen/Render/IDs.hpp>
#include <Zahlen/Render/ImmediateDrawTypes.hpp>
#include <Zahlen/Render/ParticleEmitter.hpp>
#include <Zahlen/Render/Vertex.hpp>

namespace ZHLN::Renderer {

struct BillboardBatch {
    TextureID            texture {};
    Array<BillboardQuad> quads;
    bool                 additive = false;
};

// One queued ribbon: the caller's points copied verbatim, extruded against
// the rendered view's camera at flush time (see Features/TransientDraw.hpp).
struct TransientRibbon {
    Array<FVec3> points;
    FVec4        colorStart {1.0f, 1.0f, 1.0f, 1.0f};
    FVec4        colorEnd {1.0f, 1.0f, 1.0f, 1.0f};
    float        width = 0.0f;
};

struct TransientDraws {
    Array<LineSegment>                    lines;
    Array<TransientRibbon>                ribbons;
    Array<BillboardBatch>                 billboards;
    Array<VertexPosition>                 triPositions;
    Array<VertexSurface>                  triSurfaces;
    Array<ParticleEmitterSubmission>     particleEmitters;
    Array<MeshParticleEmitterSubmission> meshParticleEmitters;

    void Clear() noexcept {
        lines.clear();
        ribbons.clear();
        billboards.clear();
        triPositions.clear();
        triSurfaces.clear();
        particleEmitters.clear();
        meshParticleEmitters.clear();
    }
};

} // namespace ZHLN::Renderer
