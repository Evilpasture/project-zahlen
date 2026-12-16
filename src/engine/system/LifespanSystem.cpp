// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "LifespanSystem.hpp"

#include <Zahlen/ECS/Entity.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/Engine/FrameTypes.hpp>
#include <ecs/EntityCommandBuffer.hpp>
#include <ecs/SystemParameters.hpp>

#include <cmath>
#include <cstddef>

namespace ZHLN {

void TickLifespans(
    ECS::Query<
        Components::LifespanComponent&,
        Components::LightComponent&,
        const Components::PendingDestroy
    >                         query,
    ECS::EntityCommandBuffer& ecb,
    FrameDt                   dt
) {
    const float step = (std::isfinite(dt.value) && dt.value > 0.0f) ? dt.value : 0.0f;

    auto entities  = query.Entities<Components::LifespanComponent>();
    auto lifespans = query.Raw<Components::LifespanComponent>();

    for (size_t i = 0; i < entities.size(); ++i) {
        const Entity entity = entities[i];
        if (query.Get<Components::PendingDestroy>(entity)) {
            continue;
        }

        Components::LifespanComponent& life = lifespans[i];
        const float                    prev = life.remaining;
        if (!std::isfinite(prev)) {
            life.remaining = 0.0f;
        } else {
            life.remaining = prev - step;
        }

        if (life.fadeLight) {
            if (auto light = query.Get<Components::LightComponent>(entity)) {
                if (life.remaining <= 0.0f) {
                    light->intensity = 0.0f;
                } else if (std::isfinite(prev) && prev > 0.0f && step > 0.0f) {
                    light->intensity *= life.remaining / prev;
                }
            }
        }

        if (life.remaining <= 0.0f) {
            life.remaining = 0.0f;
            ecb.DestroyEntity(entity);
        }
    }
}

} // namespace ZHLN
