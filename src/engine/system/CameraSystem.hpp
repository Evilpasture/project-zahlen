// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Zahlen/Engine/Components.hpp>
#include <ecs/SystemParameters.hpp>

namespace ZHLN {
class CameraHistory;
} // namespace ZHLN

namespace ZHLN {
namespace Renderer {
class RenderContext;
} // namespace Renderer

// Render-graph camera projection. Projects active viewports into the
// renderer's camera-frame cache before LOD selection and culling.
class CameraSystem {
  public:
    using CameraQuery = ECS::Query<
        const Components::CameraComponent,
        const Components::PendingDestroy>;

    static void Update(CameraQuery cameras, ECS::Res<Renderer::RenderContext> render, ECS::ResMut<CameraHistory> history, FrameDt frameDt);
};
} // namespace ZHLN
