// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Zahlen/COM/ISimulation.hpp>
#include <Zahlen/ECS/Components.hpp>
#include <ecs/ECS.hpp>
#include <physics/Physics.hpp>

#include <cstdint>
#include <vector>

namespace ZHLN::COM::SimulationTriggerBridge {

template <typename CompT>
[[nodiscard]] inline auto FindEntityWithBodyInPool(const ECS::Registry& registry, Physics::BodyID id) noexcept -> Entity {
    const auto entities = registry.GetEntitiesWith<CompT>();
    const auto raw      = registry.GetRawArray<CompT>();
    const auto count    = entities.size();
    for (size_t i = 0; i < count; ++i) {
        const Entity e = entities[i];
        if (!registry.Get<Components::PendingDestroy>(e) && Physics::BodyID(raw[i].bodyID) == id) {
            return e;
        }
    }
    return Entity::Null();
}

[[nodiscard]] inline auto ResolveBodyEntity(const ECS::Registry& registry, Physics::BodyID id) noexcept -> Entity {
    if (id == Physics::BodyID::Null()) return Entity::Null();
    if (const Entity e = FindEntityWithBodyInPool<Components::SensorComponent>(registry, id); e != Entity::Null()) {
        return e;
    }
    if (const Entity e = FindEntityWithBodyInPool<Components::CharacterBodyComponent>(registry, id); e != Entity::Null()) {
        return e;
    }
    if (const Entity e = FindEntityWithBodyInPool<Components::DynamicBodyComponent>(registry, id); e != Entity::Null()) {
        return e;
    }
    if (const Entity e = FindEntityWithBodyInPool<Components::KinematicBodyComponent>(registry, id); e != Entity::Null()) {
        return e;
    }
    return FindEntityWithBodyInPool<Components::StaticBodyComponent>(registry, id);
}

[[nodiscard]] inline auto CollectSimulationTriggerEvents(
    const PhysicsContext& sim, const ECS::Registry& registry, TriggerEvent* events, uint32_t capacity
) noexcept -> uint32_t {
    const uint32_t sensorCount = sim.CopySensorContactEvents(nullptr, 0U);
    if (sensorCount == 0U) return 0U;

    std::vector<Physics::ContactEvent> sensorContacts(sensorCount);
    const uint32_t                     copied      = sim.CopySensorContactEvents(sensorContacts.data(), sensorCount);
    const bool                         writeOutput = (events != nullptr && capacity > 0U);
    uint32_t                           total       = 0U;

    const auto emit = [&](Physics::BodyID sensorBody, Physics::BodyID otherBody, const Physics::ContactEvent& src,
                          float normalSign) noexcept {
        if (writeOutput && total < capacity) {
            events[total] = TriggerEvent {
                .sensorEntity  = ResolveBodyEntity(registry, sensorBody),
                .otherEntity   = ResolveBodyEntity(registry, otherBody),
                .sensorBody    = sensorBody,
                .otherBody     = otherBody,
                .contactPoint  = src.contactPoint,
                .contactNormal = src.contactNormal * normalSign,
                .type          = src.type,
            };
        }
        ++total;
    };

    for (uint32_t i = 0; i < copied; ++i) {
        const Physics::ContactEvent& src = sensorContacts[i];
        const bool                   s1  = sim.IsSensor(src.body1);
        const bool                   s2  = sim.IsSensor(src.body2);
        if (s1 && !s2) {
            emit(src.body1, src.body2, src, 1.0f);
        } else if (s2 && !s1) {
            emit(src.body2, src.body1, src, -1.0f);
        } else if (s1 && s2) {
            emit(src.body1, src.body2, src, 1.0f);
            emit(src.body2, src.body1, src, -1.0f);
        } else {
            const Entity e1 = ResolveBodyEntity(registry, src.body1);
            const Entity e2 = ResolveBodyEntity(registry, src.body2);
            if (e2 != Entity::Null() && registry.Get<Components::SensorComponent>(e2) &&
                (e1 == Entity::Null() || !registry.Get<Components::SensorComponent>(e1))) {
                emit(src.body2, src.body1, src, -1.0f);
            } else {
                emit(src.body1, src.body2, src, 1.0f);
            }
        }
    }
    return total;
}

} // namespace ZHLN::COM::SimulationTriggerBridge
