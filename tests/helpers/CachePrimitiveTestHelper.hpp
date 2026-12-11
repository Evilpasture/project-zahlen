// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/ISceneResourceCache.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/Render/RenderComponents.hpp>
#include <Zahlen/Physics/PhysicsValues.hpp>

namespace ZHLN::Test {

// Test-only composition using the public cache and entity APIs directly. The
// acquired refs transfer to AssetResourceBindingComponent after it is attached.
inline auto SpawnCachedPrimitive(
    IEngine& engine, ISceneResourceCache& cache, const PrimitiveRecipe& recipe,
    const MaterialConfig& materialConfig = MaterialConfig::Basic(), Physics::Pose pose = {}
) -> Entity {
    auto mesh = cache.AcquirePrimitive(recipe);
    if (!mesh.HasValue()) return {};
    auto material = cache.AcquireMaterial(materialConfig);
    if (!material.HasValue()) {
        cache.ReleaseMesh(mesh.Value().key);
        return {};
    }

    const Components::TransformComponent transform {
        .position = pose.position.Cast<float>(), .rotation = pose.rotation, .scale = pose.scale
    };
    const auto matrix = transform.GetLocalMatrix();
    const Entity entity = engine.Entities()->Spawn(
        transform,
        Components::WorldTransformComponent {.world = matrix, .previous = matrix},
        Components::MeshComponent {.buffers = mesh.Value().buffers, .materialAsset = material.Value(), .cullRadius = mesh.Value().boundsRadius},
        Components::PBRComponent {.roughness = materialConfig.roughness, .metallic = materialConfig.metallic}
    );
    if (!entity.IsValid() || !engine.Entities()->Attach(entity, AssetResourceBindingComponent {
            .meshKey = mesh.Value().key, .materialKey = material.Value()
        })) {
        if (entity.IsValid()) engine.Entities()->Despawn(entity);
        cache.ReleaseMesh(mesh.Value().key);
        cache.ReleaseMaterial(material.Value());
        return {};
    }
    return entity;
}

inline auto SpawnCachedPrimitive(
    IEngine& engine, ISceneResourceCache& cache, const PrimitiveRecipe& recipe,
    MaterialID acquiredMaterial, Physics::Pose pose = {}
) -> Entity {
    auto mesh = cache.AcquirePrimitive(recipe);
    if (!mesh.HasValue()) {
        cache.ReleaseMaterial(acquiredMaterial);
        return {};
    }
    const Components::TransformComponent transform {
        .position = pose.position.Cast<float>(), .rotation = pose.rotation, .scale = pose.scale
    };
    const auto matrix = transform.GetLocalMatrix();
    const Entity entity = engine.Entities()->Spawn(
        transform,
        Components::WorldTransformComponent {.world = matrix, .previous = matrix},
        Components::MeshComponent {.buffers = mesh.Value().buffers, .materialAsset = acquiredMaterial, .cullRadius = mesh.Value().boundsRadius},
        Components::PBRComponent {}
    );
    if (!entity.IsValid() || !engine.Entities()->Attach(entity, AssetResourceBindingComponent {
            .meshKey = mesh.Value().key, .materialKey = acquiredMaterial
        })) {
        if (entity.IsValid()) engine.Entities()->Despawn(entity);
        cache.ReleaseMesh(mesh.Value().key);
        cache.ReleaseMaterial(acquiredMaterial);
        return {};
    }
    return entity;
}

} // namespace ZHLN::Test
