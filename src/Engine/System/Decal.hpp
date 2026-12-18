// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Zahlen/Engine/Components.hpp>
#include <ECS/SystemParameters.hpp>

namespace ZHLN {
namespace Renderer {
class Context;
} // namespace Renderer

class DecalSystem {
  public:
    static void Update(ECS::Query<const Components::DecalComponent, const Components::WorldTransformComponent> decals,
                       ECS::ResMut<Renderer::Context> render);
};

}
