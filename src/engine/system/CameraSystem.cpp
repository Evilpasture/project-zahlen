// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "CameraSystem.hpp"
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

[[nodiscard]] auto RotateByWorldBasis(const Mat4x4& world, FVec3 v) noexcept -> FVec3 {
    const FVec3 xAxis = FVec3 {world[0, 0], world[1, 0], world[2, 0]}.Normalized();
    const FVec3 yAxis = FVec3 {world[0, 1], world[1, 1], world[2, 1]}.Normalized();
    const FVec3 zAxis = FVec3 {world[0, 2], world[1, 2], world[2, 2]}.Normalized();
    if (xAxis.LengthSquared() == 0.0f || yAxis.LengthSquared() == 0.0f || zAxis.LengthSquared() == 0.0f) {
        return v;
    }
    return (xAxis * v.x) + (yAxis * v.y) + (zAxis * v.z);
}

void ApplyFollowTarget(CameraSystem::CameraQuery& cameras, Entity camEntity, Components::CameraComponent& camComp, float dt) noexcept {
    auto follow = cameras.Get<Components::CameraFollowComponent>(camEntity);
    if (!follow) {
        return;
    }
    const Entity target = follow->target;
    if (target == Entity {} || !cameras.IsAlive(target) || cameras.Get<Components::PendingDestroy>(target).has_value()) {
        return;
    }

    FVec3 targetPos {};
    FVec3 worldOffset     = follow->offset;
    FVec3 worldLookOffset = follow->lookAtOffset;

    if (const auto world = cameras.Get<Components::WorldTransformComponent>(target)) {
        const FVec4 col3 = world->world.Column(3);
        targetPos        = {col3.x, col3.y, col3.z};
        if (follow->localSpaceOffset) {
            worldOffset     = RotateByWorldBasis(world->world, follow->offset);
            worldLookOffset = RotateByWorldBasis(world->world, follow->lookAtOffset);
        }
    } else if (const auto local = cameras.Get<Components::TransformComponent>(target)) {
        targetPos = local->position;
        if (follow->localSpaceOffset) {
            const Quat q    = local->rotation.Normalized();
            worldOffset     = Rotate(q, follow->offset);
            worldLookOffset = Rotate(q, follow->lookAtOffset);
        }
    } else {
        return;
    }

    const FVec3 desiredPos = targetPos + worldOffset;
    const FVec3 aimPoint   = targetPos + worldLookOffset;

    Camera& cam = camComp.camera;
    if (!follow->initialized) {
        cam.position        = desiredPos;
        follow->initialized = true;
    } else if (follow->snapDistance > 0.0f &&
               (desiredPos - cam.position).LengthSquared() > (follow->snapDistance * follow->snapDistance)) {
        cam.position = desiredPos;
    } else if (follow->smoothing <= 0.0f) {
        cam.position = desiredPos;
    } else if (std::isfinite(dt) && dt > 0.0f) {
        const float alpha = std::clamp(1.0f - std::exp(-follow->smoothing * dt), 0.0f, 1.0f);
        cam.position += (desiredPos - cam.position) * alpha;
    }

    if (follow->lookAtTarget) {
        cam.LookAt(aimPoint);
    }
}

} // namespace

void CameraSystem::Update(CameraQuery cameras, ECS::Res<Renderer::RenderContext> render, FrameDt frameDt) {
    for (Entity e: cameras.Entities<Components::CameraComponent>()) {
        if (cameras.Get<Components::PendingDestroy>(e).has_value()) {
            continue;
        }
        if (auto cComp = cameras.Get<Components::CameraComponent>(e)) {
            ApplyFollowTarget(cameras, e, *cComp, frameDt.value);
        }
    }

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
            const Camera& cam = cComp->camera;
            if (cComp->frameCounter == 0) {
                cComp->prevUnjitteredViewProj = cam.GetProjectionMatrix(static_cast<float>(res.width) / res.height) * cam.GetViewMatrix();
                cComp->unjitteredViewProj     = cComp->prevUnjitteredViewProj;
                cComp->viewProj               = cComp->unjitteredViewProj;
            } else {
                cComp->prevUnjitteredViewProj = cComp->unjitteredViewProj;
            }

            auto unjitteredProj = cam.GetProjectionMatrix(static_cast<float>(res.width) / res.height);
            cComp->unjitteredViewProj = unjitteredProj * cam.GetViewMatrix();

            // Both remaining AA modes are spatial post-processes; the camera
            // projection itself is never jittered.
            cComp->viewProj = cComp->unjitteredViewProj;

            cComp->frameCounter++;
        }
    }
}

}
