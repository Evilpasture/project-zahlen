// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#include "FreeCam.hpp"
#include <Zahlen/COM/IActionReader.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/Math/Angles.hpp>
#include <algorithm>
#include <cmath>

namespace ZHLN::FreeCam {
struct HostFreeCamOptOutComponent {};
namespace {
auto MainCamera(IEntities& entities) -> Entity {
    return entities.UniqueEntity<Components::MainCameraTagComponent>();
}
}
void Drive(Components::CameraComponent& cam, const Component& knobs, const Input& input, float dt) {
    if (!knobs.enabled || !std::isfinite(dt) || dt <= 0.0f)
        return;
    if (!knobs.lookRequiresButton || input.lookActive) {
        cam.Rotate(DegF {input.look.x * knobs.lookSensitivity}, DegF {-input.look.y * knobs.lookSensitivity});
    }
    const auto forward = cam.Forward();
    auto       right   = cam.Right();
    const auto move    = right * input.move.x + FVec3::UnitY() * input.elevate + forward * input.move.y;
    if (move.LengthSquared() > 0.0f)
        cam.position += move.Normalized() * knobs.speed * (input.sprint ? knobs.sprintMultiplier : 1.0f) * dt;
}
bool Attach(IEntities& entities, const Component& config) {
    const auto camera = MainCamera(entities);
    if (camera == Entity {} || entities.Get<Components::PendingDestroy>(camera))
        return false;
    if (!entities.Get<TagComponent>(camera) && !entities.Attach(camera, TagComponent {}))
        return false;
    if (!entities.Patch<Component>(camera, [&](auto& fc) { fc = config; }) &&
        !entities.Attach(camera, config)) {
        entities.Detach<TagComponent>(camera);
        return false;
    }
    entities.Detach<HostFreeCamOptOutComponent>(camera);
    return true;
}
bool Attach(IEntities& entities, float speed, bool lookRequiresButton) {
    const auto camera = MainCamera(entities);
    Component config {.speed = speed, .lookRequiresButton = lookRequiresButton};
    if (camera != Entity {}) {
        if (const auto* existing = entities.Get<Component>(camera)) {
            config                    = *existing;
            config.speed              = speed;
            config.lookRequiresButton = lookRequiresButton;
        }
    }
    return Attach(entities, config);
}
void Detach(IEntities& entities) {
    const auto camera = MainCamera(entities);
    if (camera == Entity {})
        return;
    // If allocation fails, retain the old state rather than immediately reseed.
    if (!entities.Get<HostFreeCamOptOutComponent>(camera) && !entities.Attach(camera, HostFreeCamOptOutComponent {}))
        return;
    entities.Detach<TagComponent>(camera);
    entities.Detach<Component>(camera);
}
void Seed(IEntities& entities) {
    const auto camera = MainCamera(entities);
    if (camera != Entity {} && !entities.Get<HostFreeCamOptOutComponent>(camera) && !entities.Get<Components::PendingDestroy>(camera)) {
        // Seed independently: a caller may intentionally attach only the tag.
        if (!entities.Get<TagComponent>(camera)) entities.Attach(camera, TagComponent {});
        if (!entities.Get<Component>(camera)) entities.Attach(camera, Component {});
    }
}

void UpdateSystem(
    Query<const TagComponent&, const Component&, Components::CameraComponent&> cameras,
    ActionReader actions, FrameDt dt
) {
    if (!actions) return;
    const Input input = actions->Read<Input>();
    cameras.Each([&](const TagComponent&, const Component& knobs, Components::CameraComponent& camera) {
        Drive(camera, knobs, input, dt.value);
    });
}
} // namespace ZHLN::FreeCam
