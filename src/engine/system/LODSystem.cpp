// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include <Zahlen/Math/Vec3.hpp>
#include "LODSystem.hpp"
#include "PrimaryCamera.hpp"
#include <Zahlen/Math/Camera.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/Threading/TaskSystem.hpp>
#include <ecs/ECS.hpp>

namespace ZHLN {
namespace {

void UpdateLODForCamera(LODSystem::LODQuery query, const Components::CameraComponent& cam) {
    auto entities = query.Entities<Components::LODComponent>();
    if (entities.empty()) {
        return;
    }

    auto lods = query.Raw<Components::LODComponent>();

    TaskSystem::ParallelFor(static_cast<uint32_t>(entities.size()), 256, [&](uint32_t start, uint32_t end, uint32_t) {
        for (uint32_t i = start; i < end; ++i) {
            Entity e        = entities[i];
            auto&  lodGroup = lods[i];
            if (lodGroup.count == 0) {
                continue;
            }

            auto meshComp = query.Get<Components::MeshComponent>(e);
            if (!meshComp) {
                continue;
            }

            FVec3 worldPos = FVec3::Zero();
            if (auto worldTrans = query.Get<Components::WorldTransformComponent>(e)) {
                const auto& world = worldTrans->world;
                worldPos = {world[0, 3], world[1, 3], world[2, 3]};
            } else if (auto trans = query.Get<Components::TransformComponent>(e)) {
                worldPos = trans->position;
            }

            const float dist = (worldPos - cam.position).Length();

            uint8_t selectedLOD = lodGroup.count - 1;

            for (uint8_t l = 0; l < lodGroup.count; ++l) {
                if (dist <= lodGroup.levels[l].distance) {
                    selectedLOD = l;
                    break;
                }
            }

            if (selectedLOD != lodGroup.currentLOD) {
                lodGroup.currentLOD = selectedLOD;
                meshComp->buffers = lodGroup.levels[selectedLOD].buffers;
            }
        }
    });
}

} // namespace

void LODSystem::GraphUpdate(LODQuery query) {
    // LOD is picked from the primary camera's distance, so a world without one
    // has no view to quantify against and nothing to choose.
    const auto primary = ResolvePrimaryCamera(query);
    if (!primary) {
        return;
    }
    UpdateLODForCamera(query, *primary->component);
}

}
