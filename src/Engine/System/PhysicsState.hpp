// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Zahlen/Common.h>
#include <Zahlen/Engine/Components.hpp>
#include <ECS/SystemParameters.hpp>
#include <Physics/Physics.hpp>
#include <vector>

namespace ZHLN {
class PhysicsContext;

// The system's own working set: the dev-only interpolation invariant flag and
// the per-frame scratch vectors owned directly by this node.
struct InterpolationScratch {
    bool                                    invariantVerified = false;
    std::vector<Physics::BodyID>            handles;
    std::vector<Entity>                     sourceEntities;
    std::vector<Physics::BodyStateSnapshot> snapshots;
};

class VisualInterpolationSystem {
  public:
    using InterpolationQuery = ECS::Query<
        const Components::DynamicBodyComponent,
        const Components::CharacterBodyComponent,
        Components::TransformComponent&,
        const Components::CharacterMotorComponent,
        const Components::CharacterMotorStateComponent,
        const Components::RagdollComponent>;

    static void Update(
        InterpolationQuery               query,
        ECS::Res<PhysicsContext>         physics,
        FrameAlpha                       alpha,
        ECS::Local<InterpolationScratch> scratch
    ) noexcept;
};

}
