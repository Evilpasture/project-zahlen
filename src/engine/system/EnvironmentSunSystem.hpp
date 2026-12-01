// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Zahlen/Engine/Components.hpp>
#include <ecs/SystemParameters.hpp>
#include <engine/AssetManager.hpp>

namespace ZHLN {
namespace ECS {
class EntityCommandBuffer;
}

// Reconciles a cooked emitter as a scene-owned directional light in UpdateGraph
// before scene cleanup, culling, and lighting run.
class EnvironmentSunSystem {
  public:
    using SunEnvQuery = ECS::Query<
        const Components::EnvironmentSunTagComponent,
        const Components::EnvironmentMapComponent,
        Components::LightComponent&,
        const Components::SunTagComponent,
        const Components::PendingDestroy>;

    static void Update(SunEnvQuery query, ECS::EntityCommandBuffer& ecb, ECS::Res<AssetManager> assets);
};

} // namespace ZHLN
