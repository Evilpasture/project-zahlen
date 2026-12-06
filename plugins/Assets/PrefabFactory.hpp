// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "ModelPrefab.hpp"
#include "PrefabSpawnParams.hpp"
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/COM/ISimulation.hpp>
#include <Zahlen/ECS/Entity.hpp>
#include <cstdint>
#include <vector>

namespace ZHLN::Assets {

[[nodiscard]] auto InstantiatePrefab(
    COM::IGraphicsDevice& graphics,
    COM::IEntities&       entities,
    COM::ISimulation&     simulation,
    const ModelPrefab&    prefab,
    const SpawnParams&    params
) -> std::vector<Entity>;

} // namespace ZHLN::Assets
