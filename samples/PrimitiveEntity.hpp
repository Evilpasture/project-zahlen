// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/ISceneResourceCache.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/Render/PrimitiveResources.hpp>
#include <Zahlen/Render/RenderComponents.hpp>

namespace ZHLN::Samples {

// Entity composition only: resource acquisition is cache-backed when possible,
// otherwise the caller's ResourceScope owns the uploaded buffers/material.
inline auto ComposePrimitive(
    IEngine& engine, ISceneResourceCache* cache, ResourceScope& fallback,
    const PrimitiveRecipe& recipe, const Physics::Pose& pose,
    const MaterialConfig& material, DrawFlags flags = DrawFlags::None
) -> Entity {
    const auto resources = PrimitiveResources::Acquire(*engine.Graphics(), cache, fallback, recipe, material, recipe.buildBLAS);
    if (!resources.HasValue()) return {};
    const Components::TransformComponent transform {
        .position = pose.position.Cast<float>(), .rotation = pose.rotation, .scale = pose.scale
    };
    const auto matrix = transform.GetLocalMatrix();
    const Entity entity = engine.Entities()->Spawn(
        transform,
        Components::WorldTransformComponent {.world = matrix, .previous = matrix},
        Components::MeshComponent {
            .buffers = resources.Value().buffers,
            .materialAsset = resources.Value().material,
            .cullRadius = resources.Value().boundsRadius,
            .flags = flags,
        },
        Components::PBRComponent {.roughness = material.roughness, .metallic = material.metallic}
    );
    if (!entity.IsValid()) {
        if (resources.Value().cacheOwned) {
            cache->ReleaseMesh(resources.Value().meshKey);
            cache->ReleaseMaterial(resources.Value().material);
        }
        return {};
    }
    if (resources.Value().cacheOwned && engine.Entities()->Attach(entity, AssetResourceBindingComponent {
            .meshKey = resources.Value().meshKey, .materialKey = resources.Value().material
        }) == nullptr) {
        engine.Entities()->Despawn(entity);
        cache->ReleaseMesh(resources.Value().meshKey);
        cache->ReleaseMaterial(resources.Value().material);
        return {};
    }
    return entity;
}

} // namespace ZHLN::Samples
