// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Stateless bridge from a procedural recipe to cached render resources.
// Callers transfer the returned leases to an entity via
// ISceneResourceCache::BindEntity() so despawning releases them automatically.

#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/ISceneResourceCache.hpp>
#include <Zahlen/COM/ISimulation.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/Physics/PhysicsShapes.hpp>
#include <Zahlen/Physics/PhysicsValues.hpp>
#include <Zahlen/Render/GeometryPrimitives.hpp>

#include <cmath>
#include <type_traits>

namespace ZHLN::PrimitiveResources {

struct Acquired {
    MeshBuffers  buffers {};
    MaterialID   material {};
    float        boundsRadius = 0.0f;
    CachedMeshID meshKey {};
    bool         cacheOwned = false;
};

[[nodiscard]] inline auto BuildGeometry(const PrimitiveRecipe& recipe) -> GeometryPrimitives::MeshData {
    switch (recipe.kind) {
        case PrimitiveKind::Box: return GeometryPrimitives::MakeBox(recipe.halfExtents, recipe.color);
        case PrimitiveKind::Plane: return GeometryPrimitives::MakePlane(recipe.radius, recipe.color);
        case PrimitiveKind::Sphere: return GeometryPrimitives::MakeSphere(recipe.radius, recipe.color);
        case PrimitiveKind::Cylinder: return GeometryPrimitives::MakeCylinder(recipe.radius, recipe.height, recipe.color);
        case PrimitiveKind::Cone: return GeometryPrimitives::MakeCone(recipe.radius, recipe.height, recipe.color);
        case PrimitiveKind::Tetrahedron: return GeometryPrimitives::MakeTetrahedron(recipe.color);
    }
    return {};
}

// Acquires through ISceneResourceCache, which the host composition
// guarantees is registered. Callers bind the returned leases onto an entity
// via cache.BindEntity().
[[nodiscard]] inline auto Acquire(
    ISceneResourceCache& cache,
    const PrimitiveRecipe& recipe, const MaterialConfig& material, bool buildBLAS = false
) -> COM::Result<Acquired> {
    PrimitiveRecipe effectiveRecipe = recipe;
    effectiveRecipe.buildBLAS = effectiveRecipe.buildBLAS || buildBLAS;
    const auto mesh = cache.AcquirePrimitive(effectiveRecipe);
    if (!mesh.HasValue()) return mesh.Error();
    const auto mat = cache.AcquireMaterial(material);
    if (!mat.HasValue()) {
        cache.ReleaseMesh(mesh.Value().key);
        return mat.Error();
    }
    return Acquired {
        .buffers = mesh.Value().buffers,
        .material = mat.Value(),
        .boundsRadius = mesh.Value().boundsRadius,
        .meshKey = mesh.Value().key,
        .cacheOwned = true,
    };
}

// One-step cached primitive entity spawn: spawns Transform + WorldTransform and
// atomically binds the cached mesh, material, MeshComponent, and PBRComponent.
// Returns Entity {} on failure with zero caller-side rollback needed.
[[nodiscard]] inline auto Spawn(
    IEngine& engine, ISceneResourceCache& cache,
    const PrimitiveRecipe& recipe, const Physics::Pose& pose = {},
    const MaterialConfig& material = MaterialConfig::Basic(), DrawFlags flags = DrawFlags::None,
    bool buildBLAS = false
) -> Entity {
    auto* entities = engine.Entities();
    if (entities == nullptr) return {};
    PrimitiveRecipe effectiveRecipe = recipe;
    effectiveRecipe.buildBLAS       = effectiveRecipe.buildBLAS || buildBLAS;
    const Components::TransformComponent transform {
        .position = pose.position.Cast<float>(), .rotation = pose.rotation, .scale = pose.scale
    };
    const auto   matrix = transform.GetLocalMatrix();
    const Entity entity = entities->Spawn(
        transform,
        Components::WorldTransformComponent {.world = matrix, .previous = matrix}
    );
    if (entity == Entity {}) return {};
    if (!cache.BindPrimitive(entity, effectiveRecipe, material, flags).HasValue()) {
        entities->Despawn(entity);
        return {};
    }
    return entity;
}

// One-step cached primitive entity spawn with an optional physics body
// (Static, Dynamic, Kinematic, or Sensor) and collision filter. Accepts
// explicit IEntities / ISimulation handles so callers without an IEngine
// pointer share the same path. Rolls back entity, cache leases, and physics
// body on failure, returning Entity {}.
[[nodiscard]] inline auto Spawn(
    IEntities& entities, ISimulation* simulation, ISceneResourceCache& cache,
    const PrimitiveRecipe& recipe, const Physics::Pose& pose,
    const MaterialConfig& material, SpawnBody body,
    const Physics::DynamicMotion& motion = {}, DrawFlags flags = DrawFlags::None,
    bool buildBLAS = false, const Physics::CollisionFilter& filter = {}
) -> Entity {
    if (body != SpawnBody::None && simulation == nullptr) return {};
    PrimitiveRecipe effectiveRecipe = recipe;
    effectiveRecipe.buildBLAS       = effectiveRecipe.buildBLAS || buildBLAS;
    const Components::TransformComponent transform {
        .position = pose.position.Cast<float>(), .rotation = pose.rotation, .scale = pose.scale
    };
    const auto   matrix = transform.GetLocalMatrix();
    const Entity entity = entities.Spawn(
        transform,
        Components::WorldTransformComponent {.world = matrix, .previous = matrix}
    );
    if (entity == Entity {}) return {};
    if (!cache.BindPrimitive(entity, effectiveRecipe, material, flags).HasValue()) {
        entities.Despawn(entity);
        return {};
    }
    if (body == SpawnBody::None) return entity;

    const auto attachBody = [&](const auto& shape) -> bool {
        if (body == SpawnBody::Static) {
            const auto created = simulation->CreateStaticBody(shape, pose, filter);
            if (!created.HasValue()) return false;
            if (entities.Attach(entity, Components::StaticBodyComponent {.bodyID = created.Value()}) == nullptr) {
                simulation->DestroyBody(created.Value());
                return false;
            }
            return true;
        }
        if (body == SpawnBody::Sensor) {
            const auto created = simulation->CreateStaticBody(shape, pose, Physics::Sensor {}, filter);
            if (!created.HasValue()) return false;
            if (entities.Attach(entity, Components::StaticBodyComponent {.bodyID = created.Value()}) == nullptr) {
                simulation->DestroyBody(created.Value());
                return false;
            }
            return true;
        }
        if (body == SpawnBody::Dynamic) {
            if constexpr (Physics::DynamicShape<decltype(shape)>) {
                const auto created = simulation->CreateDynamicBody(shape, pose, motion, filter);
                if (!created.HasValue()) return false;
                if (entities.Attach(entity, Components::DynamicBodyComponent {.bodyID = created.Value()}) == nullptr) {
                    simulation->DestroyBody(created.Value());
                    return false;
                }
                return true;
            } else {
                return false;
            }
        }
        if (body == SpawnBody::Kinematic) {
            if constexpr (Physics::DynamicShape<decltype(shape)>) {
                const auto created = simulation->CreateKinematicBody(shape, pose, filter);
                if (!created.HasValue()) return false;
                if (entities.Attach(entity, Components::KinematicBodyComponent {.bodyID = created.Value()}) == nullptr) {
                    simulation->DestroyBody(created.Value());
                    return false;
                }
                return true;
            } else {
                return false;
            }
        }
        return false;
    };

    bool bodyCreated = false;
    switch (effectiveRecipe.kind) {
        case PrimitiveKind::Box:
            bodyCreated = attachBody(Physics::Box {effectiveRecipe.halfExtents});
            break;
        case PrimitiveKind::Plane:
            bodyCreated = attachBody(Physics::Plane {});
            break;
        case PrimitiveKind::Sphere:
            bodyCreated = attachBody(Physics::Sphere {effectiveRecipe.radius});
            break;
        case PrimitiveKind::Cylinder:
            bodyCreated = attachBody(Physics::Cylinder {.halfHeight = effectiveRecipe.height * 0.5f, .radius = effectiveRecipe.radius});
            break;
        case PrimitiveKind::Cone:
            bodyCreated = attachBody(Physics::Cylinder {.halfHeight = effectiveRecipe.height * 0.5f, .radius = effectiveRecipe.radius * 0.5f});
            break;
        case PrimitiveKind::Tetrahedron:
            bodyCreated = false;
            break;
    }
    if (!bodyCreated) {
        entities.Despawn(entity);
        return {};
    }
    return entity;
}

// One-step cached primitive entity spawn with an optional physics body through
// IEngine. Rolls back all resources on failure and returns Entity {}.
[[nodiscard]] inline auto Spawn(
    IEngine& engine, ISceneResourceCache& cache,
    const PrimitiveRecipe& recipe, const Physics::Pose& pose,
    const MaterialConfig& material, SpawnBody body,
    const Physics::DynamicMotion& motion = {}, DrawFlags flags = DrawFlags::None,
    bool buildBLAS = false, const Physics::CollisionFilter& filter = {}
) -> Entity {
    auto* entities = engine.Entities();
    if (entities == nullptr) return {};
    return Spawn(*entities, engine.Simulation(), cache, recipe, pose, material, body, motion, flags, buildBLAS, filter);
}

// One-step cached stream-mesh entity spawn: spawns Transform + WorldTransform
// and atomically binds the caller-keyed stream mesh, material, MeshComponent,
// and PBRComponent. Returns Entity {} on failure.
[[nodiscard]] inline auto SpawnStreamMesh(
    IEngine& engine, ISceneResourceCache& cache,
    CachedMeshID contentKey, const MeshStreams& streams,
    const Physics::Pose& pose = {}, const MaterialConfig& material = MaterialConfig::Basic(),
    DrawFlags flags = DrawFlags::None
) -> Entity {
    auto* entities = engine.Entities();
    if (entities == nullptr) return {};
    const Components::TransformComponent transform {
        .position = pose.position.Cast<float>(), .rotation = pose.rotation, .scale = pose.scale
    };
    const auto   matrix = transform.GetLocalMatrix();
    const Entity entity = entities->Spawn(
        transform,
        Components::WorldTransformComponent {.world = matrix, .previous = matrix}
    );
    if (entity == Entity {}) return {};
    if (!cache.BindStreamMesh(entity, contentKey, streams, material, flags).HasValue()) {
        entities->Despawn(entity);
        return {};
    }
    return entity;
}

// Same as SpawnStreamMesh above, plus a matching static physics body (for
// example Physics::HeightField or Physics::TriangleMesh) attached as a
// StaticBodyComponent. Rolls back both the entity and body on failure.
template <Physics::StaticShape S>
[[nodiscard]] inline auto SpawnStreamMesh(
    IEngine& engine, ISceneResourceCache& cache,
    CachedMeshID contentKey, const MeshStreams& streams, const S& collider,
    const Physics::Pose& pose = {},
    const MaterialConfig& material = MaterialConfig::Basic(), DrawFlags flags = DrawFlags::None
) -> Entity {
    auto* entities = engine.Entities();
    auto* sim      = engine.Simulation();
    if (entities == nullptr || sim == nullptr) return {};
    const Entity entity = SpawnStreamMesh(
        engine, cache, contentKey, streams, pose, material, flags
    );
    if (entity == Entity {}) return {};
    const auto body = sim->CreateStaticBody(collider, pose);
    if (!body.HasValue()) {
        entities->Despawn(entity);
        return {};
    }
    if (entities->Attach(entity, Components::StaticBodyComponent {.bodyID = body.Value()}) == nullptr) {
        sim->DestroyBody(body.Value());
        entities->Despawn(entity);
        return {};
    }
    return entity;
}

// One-step decal entity spawn: attaches Transform, WorldTransform,
// DecalComponent (referencing caller- or ITextureCache-managed TextureIDs),
// and an optional LifespanComponent when `lifespanSeconds > 0.0f`.
// Pass `lifespanSeconds == 0.0f` for a persistent decal; negative or
// non-finite durations fail and return Entity {}.
[[nodiscard]] inline auto SpawnDecal(
    IEngine& engine, const Components::DecalComponent& decal,
    const Physics::Pose& pose = {}, float lifespanSeconds = 0.0f
) -> Entity {
    auto* entities = engine.Entities();
    if (entities == nullptr) return {};
    if (!std::isfinite(lifespanSeconds) || lifespanSeconds < 0.0f) return {};
    const Components::TransformComponent transform {
        .position = pose.position.Cast<float>(), .rotation = pose.rotation, .scale = pose.scale
    };
    const auto   matrix = transform.GetLocalMatrix();
    const Entity entity = entities->Spawn(
        transform,
        Components::WorldTransformComponent {.world = matrix, .previous = matrix},
        decal
    );
    if (entity == Entity {}) return {};
    if (lifespanSeconds > 0.0f) {
        if (entities->Attach(entity, Components::LifespanComponent {
                .remaining = lifespanSeconds,
                .total     = lifespanSeconds,
                .fadeLight = false,
            }) == nullptr) {
            entities->Despawn(entity);
            return {};
        }
    }
    return entity;
}

} // namespace ZHLN::PrimitiveResources
