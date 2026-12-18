// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
namespace ZHLN {
class PhysicsContext;
namespace ECS {
class Registry;
}
namespace CharacterMotorSystem {
void PreStep(ECS::Registry& registry, PhysicsContext& physics, float dt);
void PostStep(ECS::Registry& registry, PhysicsContext& physics);
} // namespace CharacterMotorSystem
} // namespace ZHLN
