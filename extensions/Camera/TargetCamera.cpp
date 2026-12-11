// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "TargetCamera.hpp"

#include <FreeCam/FreeCam.hpp>
#include <Zahlen/COM/IActionReader.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/ISystemScheduler.hpp>
#include <Zahlen/Math/Angles.hpp>

#include <algorithm>
#include <cmath>
#include <utility>

namespace ZHLN::CameraRig {
namespace {

using CameraQuery = Query<
    TargetComponent&, Components::CameraComponent&, const FreeCam::TagComponent*,
    Without<Components::PendingDestroy>
>;
using WorldTargetQuery = Query<
    const Components::WorldTransformComponent&, Without<Components::PendingDestroy>
>;
using LocalTargetQuery = Query<
    const Components::TransformComponent&, Without<Components::PendingDestroy>
>;

struct TargetInputSnapshot {
    Axis2DValue look {};
    float       wheel = 0.0f;
    bool        lookButton = false;
};

auto ReadInput(const IActionReader& input) -> TargetInputSnapshot {
    return {
        .look = input.MouseDelta(kPrimarySeat),
        .wheel = input.MouseWheel(kPrimarySeat),
        .lookButton = input.MouseButtonDown(MouseButton::Right, kPrimarySeat),
    };
}

void UpdateSystem(
    CameraQuery cameras, WorldTargetQuery worldTransforms, LocalTargetQuery localTransforms,
    ActionReader actions, FrameDt dt
) {
    if (!std::isfinite(dt.value) || dt.value < 0.0f || !actions) {
        return;
    }
    const TargetInputSnapshot input = ReadInput(*actions.Get());

    cameras.Each([&](
        TargetComponent& rig, Components::CameraComponent& camera,
        const FreeCam::TagComponent* freeCam
    ) {
        if (freeCam != nullptr) {
            return;
        }

        FVec3 targetPos {};
        bool hasTargetPosition = worldTransforms.Visit(rig.target, [&](const Components::WorldTransformComponent& world) {
            targetPos = {world.world[0, 3], world.world[1, 3], world.world[2, 3]};
        });
        if (!hasTargetPosition) {
            hasTargetPosition = localTransforms.Visit(rig.target, [&](const Components::TransformComponent& transform) {
                targetPos = transform.position;
            });
        }
        if (!hasTargetPosition) {
            return;
        }

        if (std::abs(input.wheel) > 0.01f) {
            rig.targetDistance = std::clamp(rig.targetDistance - input.wheel * 0.5f, 1.5f, 15.0f);
        }
        if (rig.stiffness > 0.0f) {
            const float factor = std::clamp(rig.stiffness * dt.value, 0.0f, 1.0f);
            rig.distance += (rig.targetDistance - rig.distance) * factor;
            rig.fov += (rig.targetFov - rig.fov) * factor;
        } else {
            rig.distance = rig.targetDistance;
            rig.fov = rig.targetFov;
        }
        if (input.lookButton && dt.value > 0.0f) {
            rig.yaw += input.look.x * 0.15f;
            rig.pitch = std::clamp(rig.pitch - input.look.y * 0.15f, -89.0f, 89.0f);
        }

        auto& cam = camera.camera;
        cam.yaw = DegF {rig.yaw};
        cam.pitch = DegF {rig.pitch};
        cam.fov = DegF {rig.fov};
        const float yaw = cam.yaw.ToRadians().value;
        const float pitch = cam.pitch.ToRadians().value;
        const FVec3 direction {
            std::cos(yaw) * std::cos(pitch),
            std::sin(pitch),
            std::sin(yaw) * std::cos(pitch),
        };
        if (!rig.hasInitSmoothTarget || (targetPos - rig.smoothTargetPos).LengthSquared() > 100.0f || rig.stiffness <= 0.0f) {
            rig.smoothTargetPos = targetPos;
            rig.hasInitSmoothTarget = 1;
        } else {
            rig.smoothTargetPos += (targetPos - rig.smoothTargetPos) * (1.0f - std::exp(-rig.stiffness * dt.value));
        }
        cam.position = rig.smoothTargetPos - direction.Normalized() * rig.distance + rig.targetOffset;
    });
}

} // namespace

void Seed(IEntities& entities) {
    const Entity camera = entities.UniqueEntity<Components::MainCameraTagComponent>();
    if (camera && !entities.Get<Components::PendingDestroy>(camera) && !entities.Get<TargetComponent>(camera)) {
        entities.Attach(camera, TargetComponent {});
    }
}

auto Layer::Start(IEngine& engine) -> COM::Result<void> {
    _updateSystem.Reset();
    auto* entities = engine.Entities();
    auto* scheduler = engine.Scheduler();
    if (entities == nullptr || scheduler == nullptr) {
        return COM::Error::SubsystemFailure;
    }

    auto registered = AddSystem<&UpdateSystem>(
        *scheduler, System::Stage::Render, System::Placement::Before, "CameraSystem");
    if (!registered.has_value()) {
        return COM::Error::SubsystemFailure;
    }
    _updateSystem = std::move(registered.value());
    Seed(*entities);
    _seededMainCamera = entities->UniqueEntity<Components::MainCameraTagComponent>();
    return COM::Success;
}

void Layer::BeforeRender(IEngine& engine, float) {
    auto* entities = engine.Entities();
    if (entities == nullptr) {
        return;
    }
    const Entity mainCamera = entities->UniqueEntity<Components::MainCameraTagComponent>();
    if (mainCamera.IsValid() && mainCamera != _seededMainCamera) {
        Seed(*entities);
        _seededMainCamera = mainCamera;
    }
}

void Layer::Stop(IEngine&) noexcept {
    _updateSystem.Reset();
    _seededMainCamera = {};
}

} // namespace ZHLN::CameraRig
