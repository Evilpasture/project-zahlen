// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Zahlen/Engine/Components.hpp>
#include <ecs/SystemParameters.hpp>

namespace ZHLN {
namespace Renderer {
class RenderContext;
} // namespace Renderer

// Frame-plan camera tracking and projection. Evaluates CameraFollowComponent
// targets first (even on headless zero-viewport runs), then projects active
// viewports ahead of the render graph.
class CameraSystem {
  public:
    using CameraQuery = ECS::Query<
        Components::CameraComponent&,
        Components::CameraFollowComponent&,
        const Components::WorldTransformComponent,
        const Components::TransformComponent,
        const Components::PendingDestroy>;

    static void Update(CameraQuery cameras, ECS::Res<Renderer::RenderContext> render, FrameDt frameDt);
};
} // namespace ZHLN
