// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/ECS/PrimaryCamera.hpp
//
// The one primary-camera resolution rule for hosts, tools, and tests,
// mirroring the renderer's ResolvePrimaryCamera: prefer the lowest entity
// carrying both MainCameraTagComponent and CameraComponent; otherwise the
// lowest entity carrying CameraComponent; otherwise the null key.

#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/Engine/Components.hpp>

namespace ZHLN {

[[nodiscard]] inline auto PrimaryCameraEntity(const IEntities& entities) -> Entity {
    Entity best {};
    for (const Entity entity: entities.EntitiesWith<Components::MainCameraTagComponent>()) {
        if (entities.Get<Components::CameraComponent>(entity) != nullptr && (best == Entity {} || entity < best)) {
            best = entity;
        }
    }
    if (best != Entity {}) {
        return best;
    }
    for (const Entity entity: entities.EntitiesWith<Components::CameraComponent>()) {
        if (best == Entity {} || entity < best) {
            best = entity;
        }
    }
    return best;
}

[[nodiscard]] inline auto PrimaryCamera(const IEntities& entities) -> Components::CameraComponent* {
    return entities.Get<Components::CameraComponent>(PrimaryCameraEntity(entities));
}

} // namespace ZHLN
