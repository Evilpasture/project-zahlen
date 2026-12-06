// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Scene.hpp"
#include <Zahlen/COM/IServiceRegistry.hpp>
#include "SceneExtraction.hpp"
#include "SceneFields.hpp"
#include <Zahlen/COM/IAssetImporter.hpp>
#include <Zahlen/Core/Defer.hpp>
#include <Zahlen/Core/Reflection/Enums.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Graphics/ResourceScope.hpp>
#include <SceneSpawn/SceneSpawn.hpp>
#include <Zahlen/COM/ISceneResourceCache.hpp>
#include <Zahlen/Log.hpp>
#include <Zahlen/Math/Angles.hpp>
#include <Zahlen/Math/Camera.hpp>
#include <Zahlen/Math/Transform.hpp>
#include <algorithm>
#include <array>
#include <type_traits>
#include <utility>

namespace ZHLN::Scene {

namespace {

struct EntitySpawnSlices {
    Physics::Pose          pose {};
    Physics::DynamicMotion motion {};
    DrawFlags              drawFlags = DrawFlags::None;
    COM::PrefabSpawnFlags  prefabFlags = COM::PrefabSpawnFlags::None;
    MaterialID             material {};
};

[[nodiscard]] auto MakeSpawnSlices(const Entity& entity) -> EntitySpawnSlices {
    return EntitySpawnSlices {
        .pose = {
            .position = {
                static_cast<double>(entity.transform.position.x),
                static_cast<double>(entity.transform.position.y),
                static_cast<double>(entity.transform.position.z)},
            .rotation = Quat::FromEulerDegrees({entity.transform.rotation}),
            .scale    = entity.transform.scale,
        },
        .motion = {
            .startAsleep = entity.startsAsleep,
        },
        .drawFlags = entity.drawFlags,
        .prefabFlags = COM::PrefabSpawnFlags::Animate |
                       (entity.material.emissiveVirtualLights ? COM::PrefabSpawnFlags::EmissiveVirtualLights : COM::PrefabSpawnFlags::None),
    };
}

[[nodiscard]] constexpr auto HasSurfaceMaterialOverride(const Material& material) noexcept -> bool {
    constexpr Material kDefault {};
    return material.baseColor.x != kDefault.baseColor.x ||
           material.baseColor.y != kDefault.baseColor.y ||
           material.baseColor.z != kDefault.baseColor.z ||
           material.baseColor.w != kDefault.baseColor.w ||
           material.roughness   != kDefault.roughness   ||
           material.metallic    != kDefault.metallic    ||
           material.emissive.x  != kDefault.emissive.x  ||
           material.emissive.y  != kDefault.emissive.y  ||
           material.emissive.z  != kDefault.emissive.z;
}

[[nodiscard]] auto ToMaterialConfig(const Material& material) noexcept -> COM::MaterialConfig {
    return COM::MaterialConfig {
        .baseColor = {material.baseColor.x, material.baseColor.y, material.baseColor.z, material.baseColor.w},
        .emissive  = {material.emissive.x, material.emissive.y, material.emissive.z},
        .metallic  = material.metallic,
        .roughness = material.roughness,
        .alphaMode = material.baseColor.w < 1.0f ? COM::AlphaMode::Blend : COM::AlphaMode::Opaque,
    };
}

[[nodiscard]] auto BuildMaterial(COM::IGraphicsDevice& gfx, const Material& material) -> std::expected<MaterialID, SceneError> {
    const auto result = gfx.CreateMaterial(ToMaterialConfig(material));
    if (!result.HasValue()) {
        return std::unexpected(SceneError::MaterialCreationFailed);
    }
    return result.Value();
}

auto NameEntity(COM::IEntities& entities, ZHLN::Entity entity, std::string_view name) -> bool {
    if (name.empty() || entity == ZHLN::Entity {}) {
        return entity != ZHLN::Entity {};
    }
    return entities.Attach(entity, Components::NameComponent {.name = String64(name)}) != nullptr;
}

auto StampSource(COM::IEntities& entities, ZHLN::Entity entity, const Entity& description) -> bool {
    if (entity == ZHLN::Entity {}) {
        return entity != ZHLN::Entity {};
    }
    const auto* stamped = entities.Attach(
        entity, Components::SceneSourceComponent {
                    .shape                 = description.shape,
                    .source                = ZHLN::String256 {description.source},
                    .halfExtents           = description.halfExtents,
                    .extent                = description.extent,
                    .emissiveVirtualLights = description.material.emissiveVirtualLights
                }
    );
    return stamped && entities.Attach(
                          entity, AuthoringComponent {
                                      description.material, description.body, description.startsAsleep, description.drawFlags, description.hasAmbientCube,
                                      description.ambientCube
                                  }
                      ) != nullptr;
}

[[nodiscard]] auto ValidateStructure(const Document& description) -> std::expected<void, SceneError> {
    for (const auto& entity: description.entities) {
        if (static_cast<uint8_t>(entity.shape) > static_cast<uint8_t>(ShapeKind::Cone) ||
            static_cast<uint8_t>(entity.body) > static_cast<uint8_t>(BodyKind::Kinematic))
            return std::unexpected(SceneError::InvalidEntity);
        if (entity.shape == ShapeKind::Plane && (entity.body == BodyKind::Dynamic || entity.body == BodyKind::Kinematic))
            return std::unexpected(SceneError::InvalidEntity);
        if (entity.shape == ShapeKind::Sphere && (!std::isfinite(entity.extent) || entity.extent <= 0))
            return std::unexpected(SceneError::InvalidEntity);
        if ((entity.shape == ShapeKind::Cylinder || entity.shape == ShapeKind::Cone) &&
            (!std::isfinite(entity.extent) || entity.extent <= 0 || !std::isfinite(entity.halfExtents.y) || entity.halfExtents.y <= 0))
            return std::unexpected(SceneError::InvalidEntity);
    }
    // The same condition, the same code: validation and instantiation both
    // reject an unknown type token as UnknownLightType.
    for (const auto& light: description.lights)
        if (!Reflect::StringToEnum<LightType>(light.type))
            return std::unexpected(SceneError::UnknownLightType);
    return {};
}

// The scene description names a shape and a body role. This file turns that
// into geometry (generated on the CPU), raw streams (uploaded by the device) and
// the entity the description asked for. An invalid entity is the miss, and the
// scene reports it as one code at the call site.
[[nodiscard]] auto SpawnOptionsOf(const EntitySpawnSlices& slices, bool buildBLAS) -> ZHLN::SceneSpawn::MeshOptions {
    return ZHLN::SceneSpawn::MeshOptions {
        .pose      = slices.pose,
        .motion    = slices.motion,
        .flags     = slices.drawFlags,
        .buildBLAS = buildBLAS,
    };
}

[[nodiscard]] auto BodyRoleOf(BodyKind body) noexcept -> ZHLN::SceneSpawn::BodyRole {
    switch (body) {
        case BodyKind::None:
            return ZHLN::SceneSpawn::BodyRole::None;
        case BodyKind::Static:
            return ZHLN::SceneSpawn::BodyRole::Static;
        case BodyKind::Dynamic:
            return ZHLN::SceneSpawn::BodyRole::Dynamic;
        case BodyKind::Kinematic:
            return ZHLN::SceneSpawn::BodyRole::Kinematic;
    }
    return ZHLN::SceneSpawn::BodyRole::None;
}

[[nodiscard]] auto SpawnBoxShape(
    const ZHLN::SceneSpawn::Ctx& scene, ResourceScope& fallbackScope, FVec3 halfExtents, BodyKind body,
    const EntitySpawnSlices& slices, bool buildBLAS
) -> ZHLN::Entity {
    return ZHLN::SceneSpawn::Any(
        scene, fallbackScope, COM::PrimitiveRecipe::Box(halfExtents), Physics::Box {halfExtents},
        BodyRoleOf(body), SpawnOptionsOf(slices, buildBLAS), slices.material
    );
}

[[nodiscard]] auto SpawnSphereShape(
    const ZHLN::SceneSpawn::Ctx& scene, ResourceScope& fallbackScope, float radius, BodyKind body,
    const EntitySpawnSlices& slices, bool buildBLAS
) -> ZHLN::Entity {
    return ZHLN::SceneSpawn::Any(
        scene, fallbackScope, COM::PrimitiveRecipe::Sphere(radius),
        Physics::Sphere {radius}, BodyRoleOf(body), SpawnOptionsOf(slices, buildBLAS), slices.material
    );
}

[[nodiscard]] auto SpawnCylinderShape(
    const ZHLN::SceneSpawn::Ctx& scene, ResourceScope& fallbackScope, float radius, float height, BodyKind body,
    const EntitySpawnSlices& slices, bool buildBLAS
) -> ZHLN::Entity {
    return ZHLN::SceneSpawn::Any(
        scene, fallbackScope, COM::PrimitiveRecipe::Cylinder(radius, height),
        Physics::Cylinder {.halfHeight = height * 0.5f, .radius = radius}, BodyRoleOf(body),
        SpawnOptionsOf(slices, buildBLAS), slices.material
    );
}

[[nodiscard]] auto SpawnConeShape(
    const ZHLN::SceneSpawn::Ctx& scene, ResourceScope& fallbackScope, float radius, float height, BodyKind body,
    const EntitySpawnSlices& slices, bool buildBLAS
) -> ZHLN::Entity {
    // A cone has no collision primitive of its own: the same inscribed cylinder
    // the engine's cone spawn always used carries the body.
    return ZHLN::SceneSpawn::Any(
        scene, fallbackScope, COM::PrimitiveRecipe::Cone(radius, height),
        Physics::Cylinder {.halfHeight = height * 0.5f, .radius = radius * 0.5f}, BodyRoleOf(body),
        SpawnOptionsOf(slices, buildBLAS), slices.material
    );
}

// A plane is static or nothing, and the two cases are different calls: the
// compiler refuses a plane body on anything the body cannot be.
[[nodiscard]] auto SpawnPlaneShape(
    const ZHLN::SceneSpawn::Ctx& scene, ResourceScope& fallbackScope, float extent, BodyKind body,
    const EntitySpawnSlices& slices, bool buildBLAS
) -> ZHLN::Entity {
    if (body == BodyKind::None) {
        return ZHLN::SceneSpawn::Visual(
            scene, fallbackScope, COM::PrimitiveRecipe::Plane(extent),
            SpawnOptionsOf(slices, buildBLAS), slices.material
        );
    }
    if (body != BodyKind::Static) {
        return {};
    }
    return ZHLN::SceneSpawn::Static(
        scene, fallbackScope, COM::PrimitiveRecipe::Plane(extent),
        Physics::Plane {}, SpawnOptionsOf(slices, buildBLAS), slices.material
    );
}

[[nodiscard]] auto EnsurePrefabsLoaded(
    COM::IAssetLibrary*       assets,
    COM::IGraphicsDevice&     graphics,
    COM::ISimulation&         simulation,
    const Document&           description,
    const InstantiateOptions& options,
    COM::IAssetImporters*     importers
) -> std::expected<void, SceneError> {
    for (const auto& entity: description.entities) {
        if (entity.shape != ShapeKind::Prefab)
            continue;
        if (assets == nullptr || entity.source.empty())
            return std::unexpected(SceneError::PrefabNotFound);
        const COM::StringView sourceView(entity.source);
        const auto            existing = assets->DescribePrefab(assets->PrefabHash(sourceView));
        if (existing.HasValue() && existing.Value().gpuResourcesReady)
            continue;
        if (importers == nullptr)
            return std::unexpected(SceneError::PrefabNotFound);

        // The host's registry opens the path on the host's provider and
        // dispatches it to whichever importer claims the format; the engine is
        // asked only to cache what comes back.
        COM::Result<uint64_t, COM::AssetImportError> loaded =
            options.buildBLAS
                ? importers->LoadFromVirtualPath(assets, &graphics, &simulation, sourceView)
                : importers->LoadFromVirtualPath(
                      assets, &graphics, &simulation, sourceView,
                      COM::InChain(COM::AssetImportOptions {.buildBLAS = false, .buildColliders = true})
                  );
        // Only a rejected option chain is worth retrying without one. An asset
        // this importer cannot handle at all (an unsupported BSP version, say) is
        // not going to parse differently the second time, so it is not retried.
        if (!options.buildBLAS && !loaded.HasValue() && loaded.Error() == COM::AssetImportError::UnsupportedOptions) {
            loaded = importers->LoadFromVirtualPath(assets, &graphics, &simulation, sourceView);
        }
        if (!loaded.HasValue())
            return std::unexpected(SceneError::PrefabNotFound);
        const auto loadedInfo = assets->DescribePrefab(loaded.Value());
        if (!loadedInfo.HasValue() || !loadedInfo.Value().gpuResourcesReady)
            return std::unexpected(SceneError::PrefabNotFound);
    }
    return {};
}

[[nodiscard]] auto InstantiateImpl(
    COM::IEntities&           entities,
    COM::IAssetLibrary*       assets,
    COM::IGraphicsDevice&     graphics,
    COM::ISimulation&         simulation,
    const Document&           description,
    COM::IAssetImporters*     importers,
    InstantiateOptions        options,
    COM::ISceneResourceCache* resourceCache
) -> std::expected<Instance, SceneError> {
    Instance instance;
    instance.entities.reserve(description.entities.size());
    instance.lights.reserve(description.lights.size());

    if (const auto structure = ValidateStructure(description); !structure)
        return std::unexpected(structure.error());
    if (const auto prefabs = EnsurePrefabsLoaded(assets, graphics, simulation, description, options, importers); !prefabs)
        return std::unexpected(prefabs.error());
    if (const auto valid = Validate(assets, description); !valid)
        return std::unexpected(valid.error());
    bool          committed = false;
    ResourceScope fallbackScope(graphics);
    MaterialID    pendingCachedMaterial {};
    ZHLN::Entity  spawnedCamera {};
    defer rollback([&] {
        if (!committed) {
            if (pendingCachedMaterial.IsValid() && resourceCache != nullptr) {
                resourceCache->ReleaseMaterial(pendingCachedMaterial);
                pendingCachedMaterial = MaterialID {};
            }
            if (spawnedCamera != ZHLN::Entity {}) {
                entities.Despawn(spawnedCamera);
                spawnedCamera = ZHLN::Entity {};
            }
            // Entities bound through ISceneResourceCache carry
            // AssetResourceBindingComponent, so Despawn releases their meshes
            // and inline materials automatically via IEntityLifecycle.
            for (auto e: instance.entities)
                entities.Despawn(e);
            for (auto e: instance.lights)
                entities.Despawn(e);
            fallbackScope.Release();
        } else {
            fallbackScope.Commit();
        }
    });
    const auto bindCachedMaterial = [&](ZHLN::Entity target, MaterialID mat) {
        if (resourceCache == nullptr || !mat.IsValid()) {
            return;
        }
        if (auto* binding = entities.Get<COM::AssetResourceBindingComponent>(target)) {
            if (!binding->materialKey.IsValid()) {
                binding->materialKey = mat;
                return;
            }
        } else if (entities.Attach(target, COM::AssetResourceBindingComponent {.materialKey = mat}) != nullptr) {
            return;
        }
        resourceCache->ReleaseMaterial(mat);
    };
    // Geometry, streams and bodies for the primitive shapes all come from here:
    // when ISceneResourceCache is available they are deduplicated, refcounted,
    // and recovered on device reset; otherwise fallbackScope owns rollback.
    const ZHLN::SceneSpawn::Ctx scene {
        .entities   = &entities,
        .graphics   = &graphics,
        .simulation = &simulation,
        .cache      = COM::Ref<COM::ISceneResourceCache>(resourceCache),
    };
    for (const Entity& entity: description.entities) {
        EntitySpawnSlices slices = MakeSpawnSlices(entity);

        // Material-first: every primitive entity names one registered material.
        // Structural entities (ShapeKind::Empty) carry none. Prefabs keep their
        // own authored per-part materials (and device-lost recovery rebinding)
        // unless the scene description specifies a non-default surface material.
        const bool needsMaterial =
            entity.shape != ShapeKind::Empty &&
            (entity.shape != ShapeKind::Prefab || HasSurfaceMaterialOverride(entity.material));
        if (needsMaterial) {
            if (resourceCache != nullptr) {
                const auto mat = resourceCache->AcquireMaterial(ToMaterialConfig(entity.material));
                if (!mat.HasValue()) {
                    return std::unexpected(SceneError::MaterialCreationFailed);
                }
                pendingCachedMaterial = mat.Value();
                slices.material       = mat.Value();
            } else {
                auto material = BuildMaterial(graphics, entity.material);
                if (!material) {
                    return std::unexpected(SceneError::MaterialCreationFailed);
                }
                (void)fallbackScope.Track(*material);
                slices.material = *material;
            }
        }

        switch (entity.shape) {
            case ShapeKind::Box: {
                const ZHLN::Entity created =
                    SpawnBoxShape(scene, fallbackScope, entity.halfExtents, entity.body, slices, options.buildBLAS);
                if (!created.IsValid())
                    return std::unexpected(SceneError::EntityCreationFailed);
                bindCachedMaterial(created, std::exchange(pendingCachedMaterial, MaterialID {}));
                instance.entities.push_back(created);
                if (!NameEntity(entities, created, entity.name) || !StampSource(entities, created, entity))
                    return std::unexpected(SceneError::EntityCreationFailed);
                entities.Patch<Components::MeshComponent>(created, [&](auto& mesh) { mesh.flags = mesh.flags | entity.drawFlags; });
                break;
            }
            case ShapeKind::Plane: {
                const ZHLN::Entity created =
                    SpawnPlaneShape(scene, fallbackScope, entity.extent, entity.body, slices, options.buildBLAS);
                if (!created.IsValid())
                    return std::unexpected(SceneError::EntityCreationFailed);
                bindCachedMaterial(created, std::exchange(pendingCachedMaterial, MaterialID {}));
                instance.entities.push_back(created);
                if (!NameEntity(entities, created, entity.name) || !StampSource(entities, created, entity))
                    return std::unexpected(SceneError::EntityCreationFailed);
                entities.Patch<Components::MeshComponent>(created, [&](auto& mesh) { mesh.flags = mesh.flags | entity.drawFlags; });
                break;
            }
            case ShapeKind::Sphere:
            case ShapeKind::Cylinder:
            case ShapeKind::Cone: {
                ZHLN::Entity spawned {};
                if (entity.shape == ShapeKind::Sphere) {
                    spawned = SpawnSphereShape(scene, fallbackScope, entity.extent, entity.body, slices, options.buildBLAS);
                } else if (entity.shape == ShapeKind::Cylinder) {
                    spawned = SpawnCylinderShape(
                        scene, fallbackScope, entity.extent, entity.halfExtents.y * 2, entity.body, slices, options.buildBLAS
                    );
                } else {
                    spawned = SpawnConeShape(
                        scene, fallbackScope, entity.extent, entity.halfExtents.y * 2, entity.body, slices, options.buildBLAS
                    );
                }
                if (!spawned.IsValid())
                    return std::unexpected(SceneError::EntityCreationFailed);
                bindCachedMaterial(spawned, std::exchange(pendingCachedMaterial, MaterialID {}));
                instance.entities.push_back(spawned);
                if (!NameEntity(entities, spawned, entity.name) || !StampSource(entities, spawned, entity))
                    return std::unexpected(SceneError::EntityCreationFailed);
                entities.Patch<Components::MeshComponent>(spawned, [&](auto& mesh) { mesh.flags = mesh.flags | entity.drawFlags; });
                break;
            }
            case ShapeKind::Prefab: {
                if (assets == nullptr)
                    return std::unexpected(SceneError::PrefabNotFound);
                // Kinematic prefab entities (BSP doors/buttons) have their root
                // transform driven per-frame by gameplay systems; per-part
                // bodies could never follow. Instantiate the visuals without
                // physics and hang a single kinematic box collider on the root.
                const bool kinematicRootCollider = (entity.body == BodyKind::Kinematic);
                const auto hash                  = assets->PrefabHash(COM::StringView(entity.source));

                // The library answers with the entities it created; a prefab
                // it does not have (or a kind this node cannot spawn) leaves
                // the vector empty, which is the only failure this caller
                // distinguishes.
                std::vector<ZHLN::Entity> parts;
                if (entity.body == BodyKind::None || kinematicRootCollider) {
                    parts = assets->Instantiate(hash, slices.pose, slices.prefabFlags, slices.drawFlags, slices.material);
                } else if (entity.body == BodyKind::Static) {
                    parts = assets->InstantiateStatic(hash, slices.pose, slices.prefabFlags, slices.drawFlags, slices.material);
                } else if (entity.body == BodyKind::Dynamic) {
                    parts = assets->InstantiateDynamic(
                        hash, slices.pose, slices.motion, slices.prefabFlags | COM::PrefabSpawnFlags::BoxColliders,
                        slices.drawFlags, slices.material
                    );
                }
                if (parts.empty())
                    return std::unexpected(SceneError::PrefabNotFound);
                const auto recorded = static_cast<uint32_t>(parts.size());
                if (const MaterialID mat = std::exchange(pendingCachedMaterial, MaterialID {}); mat.IsValid() && resourceCache != nullptr) {
                    bindCachedMaterial(parts[0], mat);
                    for (uint32_t i = 1; i < recorded; ++i) {
                        if (resourceCache->RetainMaterial(mat)) {
                            bindCachedMaterial(parts[i], mat);
                        }
                    }
                }
                instance.entities.insert(instance.entities.end(), parts.begin(), parts.end());
                if (!NameEntity(entities, parts[0], entity.name) || !StampSource(entities, parts[0], entity))
                    return std::unexpected(SceneError::EntityCreationFailed);

                // Every mesh part of a prop carries the same leaf ambient cube.
                if (entity.hasAmbientCube) {
                    for (uint32_t i = 0; i < recorded; ++i) {
                        entities.Attach(parts[i], Components::AmbientCubeComponent {.cube = entity.ambientCube});
                    }
                }

                if (kinematicRootCollider) {
                    // Collider extent: union of the prefab's part bounds when
                    // available (correct for BSP submodel prefabs and .mdl
                    // props alike), otherwise the description's halfExtents.
                    FVec3 half {entity.halfExtents.x, entity.halfExtents.y, entity.halfExtents.z};
                    if (const auto bounds = assets->GetPrefabBounds(hash); bounds.HasValue() && bounds.Value().hasParts) {
                        half = (bounds.Value().max - bounds.Value().min) * 0.5f *
                               std::max({slices.pose.scale.x, slices.pose.scale.y, slices.pose.scale.z});
                    }
                    half = {std::max(half.x, 0.05f), std::max(half.y, 0.05f), std::max(half.z, 0.05f)};

                    const auto body = simulation.CreateKinematicBody(
                        Physics::Box {half},
                        Physics::Pose {.position = slices.pose.position, .rotation = slices.pose.rotation}
                    );
                    if (!body.HasValue())
                        return std::unexpected(SceneError::PhysicsCreationFailed);
                    if (entities.Attach(parts[0], Components::KinematicBodyComponent {.bodyID = body.Value()}) == nullptr) {
                        simulation.DestroyBody(body.Value());
                        return std::unexpected(SceneError::EntityCreationFailed);
                    }
                }

                break;
            }
            case ShapeKind::Empty: {
                // Logic-only entity (trigger volumes): transform + source stamp,
                // no rendered geometry and no physics.
                const auto position = entity.transform.position;
                const auto rotation = Quat::FromEulerDegrees({entity.transform.rotation});
                const auto scale    = entity.transform.scale;
                const auto world    = ComposeTransform(position, rotation, scale);

                const ZHLN::Entity created = entities.Spawn(
                    Components::TransformComponent {.position = position, .rotation = rotation, .scale = scale},
                    Components::WorldTransformComponent {.world = world, .previous = world}
                );
                if (created == ZHLN::Entity {})
                    return std::unexpected(SceneError::EntityCreationFailed);
                instance.entities.push_back(created);
                if (!NameEntity(entities, created, entity.name) || !StampSource(entities, created, entity))
                    return std::unexpected(SceneError::EntityCreationFailed);
                break;
            }
        }
    }

    for (const Light& light: description.lights) {
        const auto type = ZHLN::Reflect::StringToEnum<LightType>(light.type);
        if (!type) {
            return std::unexpected(SceneError::UnknownLightType);
        }

        const auto position = light.position;
        const auto rotation = Quat::FromEulerDegrees({light.rotation});
        const auto world    = ComposeTransform(position, rotation, {1.0f, 1.0f, 1.0f});

        const auto rawDirection = light.direction;
        const auto direction    = rawDirection.LengthSquared() > 1e-8f ? rawDirection.Normalized() : rawDirection;

        const ZHLN::Entity created = entities.Spawn(
            Components::NameComponent {.name = String64(light.name)},
            Components::TransformComponent {.position = position, .rotation = rotation, .scale = {1.0f, 1.0f, 1.0f}},
            Components::WorldTransformComponent {.world = world, .previous = world},
            Components::LightComponent {
                .type             = *type,
                .color            = light.color,
                .intensity        = light.intensity,
                .radius           = light.radius,
                .direction        = direction,
                .range            = light.range,
                .castsShadow      = light.castsShadow,
                .innerConeRadians = light.innerConeRadians,
                .outerConeRadians = light.outerConeRadians,
                .pinned           = light.pinned,
                .baked            = light.baked
            },
            Components::SceneLightTagComponent {}
        );

        if (created == ZHLN::Entity {})
            return std::unexpected(SceneError::EntityCreationFailed);
        instance.lights.push_back(created);
    }

    // Ensure a main camera entity exists in the world, creating one when a
    // caller despawned it before instantiating this description.
    const auto   camera       = entities.SingletonEntity<Components::MainCameraTagComponent>();
    ZHLN::Entity cameraEntity = camera.HasValue() ? camera.Value() : ZHLN::Entity {};
    if (cameraEntity == ZHLN::Entity {}) {
        cameraEntity  = entities.Spawn(Components::MainCameraTagComponent {}, Components::CameraComponent {});
        spawnedCamera = cameraEntity;
    }
    if (cameraEntity == ZHLN::Entity {})
        return std::unexpected(SceneError::EntityCreationFailed);
    if (!entities.Get<Components::CameraComponent>(cameraEntity) && !entities.Attach(cameraEntity, Components::CameraComponent {}))
        return std::unexpected(SceneError::EntityCreationFailed);
    entities.Patch<Components::CameraComponent>(cameraEntity, [&](Components::CameraComponent& c) {
        c.camera.position = FVec3 {description.camera.position};
        c.camera.yaw      = DegF {description.camera.yaw};
        c.camera.pitch    = DegF {description.camera.pitch};
        c.camera.fov      = DegF {description.camera.fov};
    });

    // The scene description is a source of settings, not their owner: it hands
    // them to the graphics device and keeps no copy.
    const Environment& environment = description.environment;
    {
        GraphicsSettings gfx = graphics.Settings();
        CopySharedFields(gfx.post, environment);
        CopySharedFields(gfx.environment, environment);
        gfx.rayTracing.enableReflections = environment.enableRTR;
        graphics.ApplySettings(gfx);
    }

    committed = true;
    return instance;
}

} // namespace

auto Validate(const COM::IAssetLibrary* assets, const Document& description) -> std::expected<void, SceneError> {
    if (const auto structure = ValidateStructure(description); !structure)
        return structure;
    for (const auto& entity: description.entities) {
        if (entity.shape == ShapeKind::Prefab) {
            if (assets == nullptr || entity.source.empty())
                return std::unexpected(SceneError::PrefabNotFound);
            const auto info = assets->DescribePrefab(assets->PrefabHash(COM::StringView(entity.source)));
            if (!info.HasValue() || !info.Value().gpuResourcesReady)
                return std::unexpected(SceneError::PrefabNotFound);
        }
    }
    return {};
}

auto Validate(const COM::IAssetLibrary& assets, const Document& description) -> std::expected<void, SceneError> {
    return Validate(&assets, description);
}

auto Instantiate(
    COM::IEntities&           entities,
    COM::IAssetLibrary&       assets,
    COM::IGraphicsDevice&     graphics,
    COM::ISimulation&         simulation,
    const Document&           description,
    COM::IAssetImporters&     importers,
    InstantiateOptions        options,
    COM::ISceneResourceCache* resourceCache
) -> std::expected<Instance, SceneError> {
    return InstantiateImpl(entities, &assets, graphics, simulation, description, &importers, options, resourceCache);
}

auto Instantiate(COM::IEngine& engine, const Document& description, COM::IAssetImporters* importers, InstantiateOptions options)
    -> std::expected<Instance, SceneError> {
    COM::IEntities*       entities   = engine.Entities();
    COM::IGraphicsDevice* graphics   = engine.Graphics();
    COM::ISimulation*     simulation = engine.Simulation();
    if (entities == nullptr || graphics == nullptr || simulation == nullptr) {
        return std::unexpected(SceneError::EntityCreationFailed);
    }
    COM::IServiceRegistry* services      = engine.Services();
    const auto             assets        = services != nullptr ? services->Query<COM::IAssetLibrary>() : COM::Ref<COM::IAssetLibrary> {};
    const auto             resourceCache = services != nullptr ? services->Query<COM::ISceneResourceCache>() : COM::Ref<COM::ISceneResourceCache> {};
    return InstantiateImpl(
        *entities, assets.Get(), *graphics, *simulation, description, importers, options, resourceCache.Get()
    );
}

auto Instantiate(COM::IEngine& engine, const Document& description, COM::IAssetImporters& importers, InstantiateOptions options)
    -> std::expected<Instance, SceneError> {
    return Instantiate(engine, description, &importers, options);
}

auto Extract(const ZHLN::Camera& camera, const GraphicsSettings& gfx, const COM::IEntities& entities, MaterialLookup materials) -> Document {
    return ExtractSnapshot(camera, gfx, entities, materials);
}
auto Extract(COM::IEngine& engine) -> Document {
    const auto* entities = engine.Entities();
    const auto* graphics = engine.Graphics();
    if (entities == nullptr || graphics == nullptr) {
        return {};
    }
    const auto  mainCamera = entities->SingletonEntity<Components::MainCameraTagComponent>();
    const auto* cam        = mainCamera.HasValue() ? entities->Get<Components::CameraComponent>(mainCamera.Value()) : nullptr;
    return Extract(
        cam ? cam->camera : ZHLN::Camera {}, graphics->Settings(), *entities,
        MaterialLookup {graphics, [](const void* ctx, MaterialID id) -> std::optional<COM::MaterialConfig> {
                            const auto material = static_cast<const COM::IGraphicsDevice*>(ctx)->FindMaterial(id);
                            return material.HasValue() ? std::optional<COM::MaterialConfig>(material.Value()) : std::nullopt;
                        }}
    );
}
} // namespace ZHLN::Scene
