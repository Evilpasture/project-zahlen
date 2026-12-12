// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <Zahlen/Common.h>
#include <Zahlen/Engine/Components.hpp>
#include <ecs/SystemParameters.hpp>

namespace ZHLN {
class LODSystem {
  public:
    using LODQuery = ECS::Query<
        Components::LODComponent&, Components::MeshComponent&, const Components::CameraComponent,
        const Components::MainCameraTagComponent, const Components::WorldTransformComponent,
        const Components::TransformComponent>;

    static void GraphUpdate(LODQuery query);
};
}
