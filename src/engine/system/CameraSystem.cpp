// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "CameraSystem.hpp"
#include <engine/CameraHistory.hpp>
#include <Zahlen/Math/Camera.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include <Zahlen/Math/Quat.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/Math/Vec4.hpp>
#include <render/RenderContext.hpp>
#include <algorithm>
#include <cmath>

namespace ZHLN {
namespace {

} // namespace

void CameraSystem::Update(CameraQuery cameras, ECS::Res<Renderer::RenderContext> render, ECS::ResMut<CameraHistory> history, FrameDt frameDt) {
    (void)frameDt;
    const auto res = render->GetViewport();
    if (res.width == 0 || res.height == 0) {
        return;
    }

    for (Entity e: cameras.Entities<Components::CameraComponent>()) {
        if (cameras.Get<Components::PendingDestroy>(e).has_value()) {
            continue;
        }
        if (auto cComp = cameras.Get<Components::CameraComponent>(e)) {
            // Each camera entity projects its own pose: no shared camera.
            auto& frame = history->Frame(e);
            const Mat4x4 viewProj = cComp->GetProjectionMatrix(static_cast<float>(res.width) / res.height) * cComp->GetViewMatrix();
            frame.prevViewProj = frame.frameCounter == 0 ? viewProj : frame.viewProj;
            frame.viewProj     = viewProj;
            frame.frameCounter++;
        }
    }
}
} // namespace ZHLN
