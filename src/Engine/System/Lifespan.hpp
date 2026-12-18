// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/Engine/FrameTypes.hpp>
#include <ECS/SystemParameters.hpp>

namespace ZHLN {
namespace ECS { class EntityCommandBuffer; }

void TickLifespans(
    ECS::Query<
        Components::LifespanComponent&,
        Components::LightComponent&,
        const Components::PendingDestroy
    >                         query,
    ECS::EntityCommandBuffer& ecb,
    FrameDt                   dt
);

} // namespace ZHLN
