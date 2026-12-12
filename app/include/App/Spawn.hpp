// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// App/Spawn.hpp
//
// Batteries-included primitive spawning for application code. These are plain
// free functions over the one context every layer already receives
// (IEngine&): they factor out the boilerplate that used to be copy-pasted
// into every host -- lazy ISceneResourceCache lookup, ResourceScope fallback
// ownership when no cache claims the upload, physics body creation, and
// rollback on partial failure.
//
// Ownership stays explicit and visible at the call site: the caller passes
// the ResourceScope that uncached uploads/materials are tracked in, and keeps
// that scope alive for as long as the spawned entities refer to them. Cached
// resources are entity-bound via AssetResourceBindingComponent instead.

#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/COM/ISceneResourceCache.hpp>
#include <Zahlen/COM/IServiceRegistry.hpp>
#include <Zahlen/COM/ISimulation.hpp>
#include <Zahlen/Core/COM/Ref.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/Physics/PhysicsShapes.hpp>
#include <Zahlen/Physics/PhysicsValues.hpp>
#include <Zahlen/Render/PrimitiveResources.hpp>
#include <Zahlen/Render/ResourceScope.hpp>

#include <cstdint>

namespace ZHLN {

// Physics role for a spawned primitive. None is visual-only.
enum class SpawnBody : uint8_t { None, Static, Dynamic, Kinematic };

// Spawn a procedural primitive. Uses ISceneResourceCache when a cache service
// is registered (resources become entity-bound), otherwise uploads through
// `resources`. Returns the entity, or an invalid Entity on failure with any
// partially created entity/body already rolled back.
inline auto SpawnPrimitive(
    IEngine& engine, ResourceScope& resources, const PrimitiveRecipe& recipe,
    const Physics::Pose& pose = {}, const MaterialConfig& material = MaterialConfig::Basic(),
    SpawnBody body = SpawnBody::None
) -> Entity {
    if (engine.Graphics() == nullptr || engine.Entities() == nullptr || engine.Simulation() == nullptr) {
        return {};
    }
    auto& graphics   = *engine.Graphics();
    auto& entities   = *engine.Entities();
    auto& simulation = *engine.Simulation();

    // A device recreation since the last spawn retires stale fallback handles
    // without issuing cross-generation destruction calls.
    (void)resources.SyncGeneration();

    // Keep the Ref alive for the whole spawn: `cache` is passed to
    // PrimitiveResources::Acquire and used again by releaseAcquired() below,
    // so it must not be a raw pointer taken from a temporary COM::Ref.
    COM::Ref<ISceneResourceCache> cacheRef;
    ISceneResourceCache*          cache = nullptr;
    if (auto* services = engine.Services(); services != nullptr) {
        cacheRef = services->Query<ISceneResourceCache>();
        cache    = cacheRef.Get();
    }

    const auto acquired = PrimitiveResources::Acquire(graphics, cache, resources, recipe, material, recipe.buildBLAS);
    if (!acquired.HasValue()) {
        return {};
    }
    const auto releaseAcquired = [&]() {
        if (acquired.Value().cacheOwned && cache != nullptr) {
            cache->ReleaseMesh(acquired.Value().meshKey);
            cache->ReleaseMaterial(acquired.Value().material);
        }
    };

    const Components::TransformComponent transform {
        .position = pose.position.Cast<float>(), .rotation = pose.rotation, .scale = pose.scale
    };
    const auto world  = transform.GetLocalMatrix();
    const Entity entity = entities.Spawn(
        transform,
        Components::WorldTransformComponent {.world = world, .previous = world},
        Components::MeshComponent {
            .buffers       = acquired.Value().buffers,
            .materialAsset = acquired.Value().material,
            .cullRadius    = acquired.Value().boundsRadius,
        },
        Components::PBRComponent {.roughness = material.roughness, .metallic = material.metallic}
    );
    if (!entity.IsValid()) {
        releaseAcquired();
        return {};
    }
    if (acquired.Value().cacheOwned &&
        entities.Attach(entity, AssetResourceBindingComponent {
            .meshKey = acquired.Value().meshKey, .materialKey = acquired.Value().material
        }) == nullptr) {
        entities.Despawn(entity);
        releaseAcquired();
        return {};
    }
    if (body == SpawnBody::None) {
        return entity;
    }

    const auto attachWithShape = [&](auto shape) -> bool {
        switch (body) {
            case SpawnBody::Static: {
                auto created = simulation.CreateStaticBody(shape, pose);
                if (!created.HasValue()) {
                    return false;
                }
                if (entities.Attach(entity, Components::StaticBodyComponent {.bodyID = created.Value()}) == nullptr) {
                    simulation.DestroyBody(created.Value());
                    return false;
                }
                return true;
            }
            case SpawnBody::Dynamic: {
                auto created = simulation.CreateDynamicBody(shape, pose, Physics::DynamicMotion {});
                if (!created.HasValue()) {
                    return false;
                }
                if (entities.Attach(entity, Components::DynamicBodyComponent {.bodyID = created.Value()}) == nullptr) {
                    simulation.DestroyBody(created.Value());
                    return false;
                }
                return true;
            }
            case SpawnBody::Kinematic: {
                auto created = simulation.CreateKinematicBody(shape, pose);
                if (!created.HasValue()) {
                    return false;
                }
                if (entities.Attach(entity, Components::KinematicBodyComponent {.bodyID = created.Value()}) == nullptr) {
                    simulation.DestroyBody(created.Value());
                    return false;
                }
                return true;
            }
            case SpawnBody::None:
                return true;
        }
        return false;
    };

    bool attached = false;
    switch (recipe.kind) {
        case PrimitiveKind::Box:
            attached = attachWithShape(Physics::Box {.halfExtents = recipe.halfExtents});
            break;
        case PrimitiveKind::Sphere:
            attached = attachWithShape(Physics::Sphere {.radius = recipe.radius});
            break;
        case PrimitiveKind::Cylinder:
            attached = attachWithShape(Physics::Cylinder {.halfHeight = recipe.height * 0.5f, .radius = recipe.radius});
            break;
        case PrimitiveKind::Plane: {
            // A plane shape is only legal for a static body. Handled outside
            // attachWithShape so the dynamic/kinematic creation branches are
            // never instantiated for Plane.
            if (body != SpawnBody::Static) {
                entities.Despawn(entity);
                return {};
            }
            auto created = simulation.CreateStaticBody(Physics::Plane {}, pose);
            if (!created.HasValue()) {
                entities.Despawn(entity);
                return {};
            }
            if (entities.Attach(entity, Components::StaticBodyComponent {.bodyID = created.Value()}) == nullptr) {
                simulation.DestroyBody(created.Value());
                entities.Despawn(entity);
                return {};
            }
            return entity;
        }
        case PrimitiveKind::Cone:
        case PrimitiveKind::Tetrahedron:
            // No primitive physics shape matches these meshes.
            attached = false;
            break;
    }
    if (!attached) {
        entities.Despawn(entity);
        return {};
    }
    return entity;
}

inline auto SpawnBox(
    IEngine& engine, ResourceScope& resources, FVec3 halfExtents,
    const Physics::Pose& pose = {}, const MaterialConfig& material = MaterialConfig::Basic(),
    SpawnBody body = SpawnBody::None
) -> Entity {
    return SpawnPrimitive(engine, resources, PrimitiveRecipe::Box(halfExtents), pose, material, body);
}

inline auto SpawnPlane(
    IEngine& engine, ResourceScope& resources, float extent,
    const Physics::Pose& pose = {}, const MaterialConfig& material = MaterialConfig::Basic(),
    SpawnBody body = SpawnBody::Static
) -> Entity {
    return SpawnPrimitive(engine, resources, PrimitiveRecipe::Plane(extent), pose, material, body);
}

} // namespace ZHLN
