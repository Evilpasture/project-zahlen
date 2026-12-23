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
#include <utility>
#include <vector>

namespace ZHLN::Assets {

[[nodiscard]] auto InstantiatePrefab(
    IGraphicsDevice& graphics,
    IEntities&       entities,
    ISimulation&     simulation,
    PrefabID         prefabId,
    const ModelPrefab&    prefab,
    const SpawnParams&    params,
    std::vector<std::pair<Entity, PrefabPartID>>* outPartBindings = nullptr
) -> std::vector<Entity>;

} // namespace ZHLN::Assets
