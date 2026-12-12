// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Zahlen/Math/Vec3.hpp>
// clang-format off
#include <Jolt/Jolt.h>
// clang-format on
#include <Jolt/Math/Vec3.h>
#include <Zahlen/Engine/Components.hpp>
#include <render/SceneData.hpp>
#include <ecs/SystemParameters.hpp>
#include <utility>

namespace ZHLN {

class LightingSystem {
  public:
    using SunQuery = ECS::Query<const Components::LightComponent, const Components::WorldTransformComponent,
                                const Components::TransformComponent, const Components::SunTagComponent,
                                const Components::EnvironmentSunTagComponent>;
    struct SunLight {
        FVec3 direction;
        FVec3 color;
        float intensity;
        bool fromEnvironment;
    };

    // Read-only: the system ranks lights and publishes them, and the shadow
    // budget is no longer its business. Which lights get a shadow tile is
    // decided where the tiles are (the renderer's shadow atlas).
    static void Update(ECS::Query<const Components::LightComponent, const Components::WorldTransformComponent,
                                  const Components::TransformComponent> query,
                       ECS::Query<const Components::CameraComponent, const Components::MainCameraTagComponent> cameraQuery,
                       ECS::ResMut<Renderer::SceneData> scene);

    static SunLight GetSun(SunQuery reg) noexcept;
    static std::pair<FVec3, float> GetSunDirectionAndIntensity(SunQuery reg) noexcept;
};
} // namespace ZHLN
