// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// App/Spawn.hpp
//
// Batteries-included primitive spawning for application code. Deferred by
// design: these free functions only spawn an entity with a transform and a
// PrimitiveRecipeComponent intent. The assets plugin's resolution system
// later acquires mesh/material through ISceneResourceCache, creates any
// requested physics body, and attaches the render/physics components --
// so spawning never blocks on GPU or physics work, never depends on layer
// or plugin start order, and the caller gets a valid Entity immediately.

#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/COM/ISceneResourceCache.hpp>
#include <Zahlen/COM/IServiceRegistry.hpp>
#include <Zahlen/ECS/ScopedEntity.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/Physics/PhysicsValues.hpp>

#include <cstdint>

namespace ZHLN {

inline auto SpawnPrimitive(
    IEngine& engine, const PrimitiveRecipe& recipe,
    const Physics::Pose& pose = {}, const MaterialConfig& material = MaterialConfig::Basic(),
    SpawnBody body = SpawnBody::None, const Physics::DynamicMotion& motion = {}
) -> Entity {
    if (engine.Entities() == nullptr) {
        return {};
    }
    auto& entities = *engine.Entities();
    const Components::TransformComponent transform {
        .position = pose.position.Cast<float>(), .rotation = pose.rotation, .scale = pose.scale
    };
    const auto world = transform.GetLocalMatrix();
    return entities.Spawn(
        transform,
        Components::WorldTransformComponent {.world = world, .previous = world},
        PrimitiveRecipeComponent {.recipe = recipe, .material = material, .body = body, .motion = motion}
    );
}

inline auto SpawnBox(
    IEngine& engine, FVec3 halfExtents,
    const Physics::Pose& pose = {}, const MaterialConfig& material = MaterialConfig::Basic(),
    SpawnBody body = SpawnBody::None, const Physics::DynamicMotion& motion = {}
) -> Entity {
    return SpawnPrimitive(engine, PrimitiveRecipe::Box(halfExtents), pose, material, body, motion);
}

inline auto SpawnPlane(
    IEngine& engine, float extent,
    const Physics::Pose& pose = {}, const MaterialConfig& material = MaterialConfig::Basic(),
    SpawnBody body = SpawnBody::Static, const Physics::DynamicMotion& motion = {}
) -> Entity {
    return SpawnPrimitive(engine, PrimitiveRecipe::Plane(extent), pose, material, body, motion);
}

// RAII variants for entities whose lifetime matches a C++ object (a
// layer member, a tool): the returned guard despawns on destruction, so
// the owner needs no Stop() cleanup and no validity check.
inline auto SpawnBoxScoped(
    IEngine& engine, FVec3 halfExtents,
    const Physics::Pose& pose = {}, const MaterialConfig& material = MaterialConfig::Basic(),
    SpawnBody body = SpawnBody::None, const Physics::DynamicMotion& motion = {}
) -> ScopedEntity {
    return ScopedEntity(engine.Entities(), SpawnBox(engine, halfExtents, pose, material, body, motion));
}

inline auto SpawnPlaneScoped(
    IEngine& engine, float extent,
    const Physics::Pose& pose = {}, const MaterialConfig& material = MaterialConfig::Basic(),
    SpawnBody body = SpawnBody::Static, const Physics::DynamicMotion& motion = {}
) -> ScopedEntity {
    return ScopedEntity(engine.Entities(), SpawnPlane(engine, extent, pose, material, body, motion));
}

} // namespace ZHLN
