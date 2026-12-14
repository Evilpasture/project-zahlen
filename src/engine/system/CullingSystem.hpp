// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include <Zahlen/Math/Camera.hpp>
#include <Zahlen/Common.h>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/ECS/Entity.hpp>
#include <engine/EngineServices.hpp>
#include <Zahlen/Core/Profiler.hpp>
#include <Zahlen/Render/Types.hpp>
#include <ecs/SystemParameters.hpp>
#include <array>

namespace ZHLN {
namespace Renderer {
class RenderContext;
struct SceneData;
} // namespace Renderer

// The culling pass's working set: the planes it derived this frame, the
// freeze-frame corners, and whether the last frame was frozen. This is the
// algorithm's scratch -- the pass writes it and reads it back, and nothing else
// has any business with it -- so it belongs to the node that owns the pass
// (ECS::Local<CullingScratch>) rather than to the world.
//
// The counters the pass publishes are a different thing: they are read by the
// overlay, the crash dump and the render tests, so they live on World and enter
// the render graph through RenderServices (ECS::ResMut<CullingStats>).
struct CullingScratch {
    Frustum                  mainFrustum {};
    Frustum                  shadowFrustum {};
    std::array<FVec3, 8> frustumCorners {};
    bool                     wasFrozen = false;

    // The dev-only invariant check runs once per pass instance. That it already
    // ran is state, so it sits here with the pass that owns it instead of inside
    // a function-local static in a free function.
    bool invariantsVerified = false;
};

class CullingSystem {
  public:
    using CullingQuery = ECS::Query<
        const Components::MeshComponent, const Components::WorldTransformComponent, Components::CameraComponent&,
        const Components::MainCameraTagComponent, const Components::LightComponent, const Components::SunTagComponent,
        const Components::EnvironmentSunTagComponent, const Components::TransformComponent>;

    // Reflected graph entry point. The pass owns its scratch (ECS::Local), reads
    // the camera entity's pose from the registry, and writes the counters it
    // publishes into the world's CullingStats service.
    static void GraphUpdate(CullingQuery query, ECS::Res<Renderer::RenderContext> render, ECS::Res<CameraHistory> history,
                            ECS::ResMut<CullingStats> stats,
                            ECS::ResMut<VisibilityState> visibility, ECS::Local<CullingScratch> scratch);

    // The freeze-frame debug view. The corners are derived from the resolved
    // camera's frozen view-projection matrix passed in by the caller.
    static void DrawDebugFrustum(const CullingStats& stats, const Mat4x4& frozenViewProj, Renderer::SceneData& scene);

  private:
    static void UpdateCore(CullingQuery query, const Renderer::RenderContext& rc, Components::CameraComponent& camComp,
                           const Mat4x4& viewProj, bool engineCam,
                           CullingScratch& scratch, CullingStats& stats, VisibilityState& visibility);
};

// The eight world-space corners of a view-projection, in the order the debug
// edges expect. Shared by the freeze path (which stores them) and the debug draw
// (which draws them).
[[nodiscard]] std::array<FVec3, 8> FrustumCornersFromViewProj(const Mat4x4& viewProj) noexcept;

} // namespace ZHLN
