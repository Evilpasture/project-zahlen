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
#include <Zahlen/Render/ResourceScope.hpp>
#include <Zahlen/COM/ISceneResourceCache.hpp>
#include <Zahlen/Physics/PhysicsShapes.hpp>
#include <Zahlen/Render/GeometryPrimitives.hpp>
#include <Zahlen/Render/MeshUpload.hpp>
#include <Zahlen/Render/RenderComponents.hpp>
#include <Zahlen/Log.hpp>
#include <Zahlen/Math/Angles.hpp>
#include <Zahlen/Math/Camera.hpp>
#include <Zahlen/Math/Transform.hpp>
#include <algorithm>
#include <array>
#include <type_traits>
#include <utility>
#include <vector>

namespace ZHLN::Scene {

namespace {

struct EntitySpawnSlices {
    Physics::Pose          pose {};
    Physics::DynamicMotion motion {};
    DrawFlags              drawFlags = DrawFlags::None;
    PrefabSpawnFlags  prefabFlags = PrefabSpawnFlags::None;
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
        .prefabFlags = PrefabSpawnFlags::Animate |
                       (entity.material.emissiveVirtualLights ? PrefabSpawnFlags::EmissiveVirtualLights : PrefabSpawnFlags::None),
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

[[nodiscard]] auto ToMaterialConfig(const Material& material) noexcept -> MaterialConfig {
    return MaterialConfig {
        .baseColor = {material.baseColor.x, material.baseColor.y, material.baseColor.z, material.baseColor.w},
        .emissive  = {material.emissive.x, material.emissive.y, material.emissive.z},
        .metallic  = material.metallic,
        .roughness = material.roughness,
        .alphaMode = material.baseColor.w < 1.0f ? AlphaMode::Blend : AlphaMode::Opaque,
    };
}

[[nodiscard]] auto SameMaterialConfig(const MaterialConfig& a, const MaterialConfig& b) noexcept -> bool {
    return a.baseColor.x == b.baseColor.x && a.baseColor.y == b.baseColor.y && a.baseColor.z == b.baseColor.z &&
           a.baseColor.w == b.baseColor.w && a.emissive.x == b.emissive.x && a.emissive.y == b.emissive.y &&
           a.emissive.z == b.emissive.z && a.metallic == b.metallic && a.roughness == b.roughness &&
           a.normalScale == b.normalScale && a.occlusionStrength == b.occlusionStrength &&
           a.alphaCutoff == b.alphaCutoff && a.albedoMap == b.albedoMap && a.normalMap == b.normalMap &&
           a.pbrMap == b.pbrMap && a.emissiveMap == b.emissiveMap && a.occlusionMap == b.occlusionMap &&
           a.alphaMode == b.alphaMode && a.doubleSided == b.doubleSided && a.unlit == b.unlit;
}

auto NameEntity(IEntities& entities, ZHLN::Entity entity, std::string_view name) -> bool {
    if (name.empty() || entity == ZHLN::Entity {}) {
        return entity != ZHLN::Entity {};
    }
    return entities.Attach(entity, Components::NameComponent {.name = String64(name)}) != nullptr;
}

auto StampSource(IEntities& entities, ZHLN::Entity entity, const Entity& description) -> bool {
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
[[nodiscard]] auto EnsurePrefabsLoaded(
    IAssetLibrary*       assets,
    IGraphicsDevice&     graphics,
    ISimulation&         simulation,
    const Document&           description,
    const InstantiateOptions& options,
    IAssetImporters*     importers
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
        COM::Result<uint64_t, AssetImportError> loaded =
            options.buildBLAS
                ? importers->LoadFromVirtualPath(assets, &graphics, &simulation, sourceView)
                : importers->LoadFromVirtualPath(
                      assets, &graphics, &simulation, sourceView,
                      COM::InChain(AssetImportOptions {.buildBLAS = false, .buildColliders = true})
                  );
        // Only a rejected option chain is worth retrying without one. An asset
        // this importer cannot handle at all (an unsupported BSP version, say) is
        // not going to parse differently the second time, so it is not retried.
        if (!options.buildBLAS && !loaded.HasValue() && loaded.Error() == AssetImportError::UnsupportedOptions) {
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
    IEngine*             engine,
    IEntities&           entities,
    IAssetLibrary*       assets,
    IGraphicsDevice&     graphics,
    ISimulation&         simulation,
    const Document&      description,
    IAssetImporters*     importers,
    InstantiateOptions   options,
    ISceneResourceCache* resourceCache
) -> std::expected<Instance, SceneError> {
    Instance instance;
    if (engine != nullptr) instance.fallbackResources.Reset(*engine->Graphics());
    else instance.fallbackResources.Reset(graphics);
    instance.entities.reserve(description.entities.size());
    instance.lights.reserve(description.lights.size());

    if (const auto structure = ValidateStructure(description); !structure)
        return std::unexpected(structure.error());
    if (const auto prefabs = EnsurePrefabsLoaded(assets, graphics, simulation, description, options, importers); !prefabs)
        return std::unexpected(prefabs.error());
    if (const auto valid = Validate(assets, description); !valid)
        return std::unexpected(valid.error());
    bool       committed = false;
    MaterialID pendingCachedMaterial {};
    std::vector<std::pair<MaterialConfig, MaterialID>> fallbackMaterials;
    ZHLN::Entity spawnedCamera {};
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
        }
    });
    const auto bindCachedMaterial = [&](ZHLN::Entity target, MaterialID mat) {
        if (resourceCache == nullptr || !mat.IsValid()) {
            return;
        }
        if (auto* binding = entities.Get<AssetResourceBindingComponent>(target)) {
            if (!binding->materialKey.IsValid()) {
                binding->materialKey = mat;
                return;
            }
        } else if (entities.Attach(target, AssetResourceBindingComponent {.materialKey = mat}) != nullptr) {
            return;
        }
        resourceCache->ReleaseMaterial(mat);
    };
    // Primitive resources are acquired directly from the runtime cache when
    // available; uncached uploads are owned by this instance's ResourceScope.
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
                const MaterialConfig config = ToMaterialConfig(entity.material);
                const auto existing = std::find_if(fallbackMaterials.begin(), fallbackMaterials.end(), [&](const auto& entry) {
                    return SameMaterialConfig(entry.first, config);
                });
                if (existing != fallbackMaterials.end()) {
                    slices.material = existing->second;
                } else {
                    const auto mat = graphics.CreateMaterial(config);
                    if (!mat.HasValue()) {
                        return std::unexpected(SceneError::MaterialCreationFailed);
                    }
                    slices.material = mat.Value();
                    fallbackMaterials.emplace_back(config, slices.material);
                    instance.fallbackResources.Track(slices.material);
                }
            }
        }

        switch (entity.shape) {
            case ShapeKind::Box:
            case ShapeKind::Plane:
            case ShapeKind::Sphere:
            case ShapeKind::Cylinder:
            case ShapeKind::Cone: {
                PrimitiveRecipe recipe {};
                switch (entity.shape) {
                    case ShapeKind::Box:
                        recipe = PrimitiveRecipe::Box(entity.halfExtents);
                        break;
                    case ShapeKind::Plane:
                        recipe = PrimitiveRecipe::Plane(entity.extent);
                        break;
                    case ShapeKind::Sphere:
                        recipe = PrimitiveRecipe::Sphere(entity.extent);
                        break;
                    case ShapeKind::Cylinder:
                        recipe = PrimitiveRecipe::Cylinder(entity.extent, entity.halfExtents.y * 2);
                        break;
                    case ShapeKind::Cone:
                        recipe = PrimitiveRecipe::Cone(entity.extent, entity.halfExtents.y * 2);
                        break;
                    default:
                        break;
                }
                recipe.buildBLAS = options.buildBLAS;
                MeshBuffers buffers {};
                AssetID meshKey {};
                float cullRadius = 0.0f;
                if (resourceCache != nullptr) {
                    const auto acquired = resourceCache->AcquirePrimitive(recipe);
                    if (!acquired.HasValue()) return std::unexpected(SceneError::EntityCreationFailed);
                    buffers = acquired.Value().buffers;
                    meshKey = acquired.Value().key;
                    cullRadius = acquired.Value().boundsRadius;
                } else {
                    const auto geometry = [&]() {
                        switch (recipe.kind) {
                            case PrimitiveKind::Box: return GeometryPrimitives::MakeBox(recipe.halfExtents, recipe.color);
                            case PrimitiveKind::Plane: return GeometryPrimitives::MakePlane(recipe.radius, recipe.color);
                            case PrimitiveKind::Sphere: return GeometryPrimitives::MakeSphere(recipe.radius, recipe.color);
                            case PrimitiveKind::Cylinder: return GeometryPrimitives::MakeCylinder(recipe.radius, recipe.height, recipe.color);
                            case PrimitiveKind::Cone: return GeometryPrimitives::MakeCone(recipe.radius, recipe.height, recipe.color);
                            case PrimitiveKind::Tetrahedron: return GeometryPrimitives::MakeTetrahedron(recipe.color);
                        }
                        return GeometryPrimitives::MeshData {};
                    }();
                    const auto uploaded = MeshUpload::Upload(
                        graphics,
                        MeshUpload::Streams::From(geometry.positions, geometry.indices, geometry.tangentFrames, geometry.surfaces),
                        {.buildBLAS = options.buildBLAS}
                    );
                    if (!uploaded.HasValue()) return std::unexpected(SceneError::EntityCreationFailed);
                    buffers = uploaded.Value();
                    cullRadius = geometry.BoundsRadius();
                    instance.fallbackResources.Track(buffers);
                }
                const MaterialConfig materialConfig = ToMaterialConfig(entity.material);
                const auto matrix = ComposeTransform(slices.pose.position.Cast<float>(), slices.pose.rotation, slices.pose.scale);
                const auto created = entities.Spawn(
                    Components::TransformComponent {
                        .position = slices.pose.position.Cast<float>(), .rotation = slices.pose.rotation, .scale = slices.pose.scale
                    },
                    Components::WorldTransformComponent {.world = matrix, .previous = matrix},
                    Components::MeshComponent {
                        .buffers = buffers, .materialAsset = slices.material, .cullRadius = cullRadius, .flags = slices.drawFlags
                    },
                    Components::PBRComponent {.roughness = materialConfig.roughness, .metallic = materialConfig.metallic}
                );
                if (!created.IsValid()) {
                    if (resourceCache != nullptr) resourceCache->ReleaseMesh(meshKey);
                    return std::unexpected(SceneError::EntityCreationFailed);
                }
                if (resourceCache != nullptr && !entities.Attach(created, AssetResourceBindingComponent {.meshKey = meshKey})) {
                    resourceCache->ReleaseMesh(meshKey);
                    entities.Despawn(created);
                    return std::unexpected(SceneError::EntityCreationFailed);
                }
                const auto attachBody = [&](const auto& shape) {
                    if (entity.body == BodyKind::None) return true;
                    if (entity.body == BodyKind::Static) {
                        const auto body = simulation.CreateStaticBody(shape, slices.pose);
                        if (!body.HasValue()) return false;
                        if (entities.Attach(created, Components::StaticBodyComponent {.bodyID = body.Value()}) == nullptr) {
                            simulation.DestroyBody(body.Value());
                            return false;
                        }
                        return true;
                    }
                    if (entity.body == BodyKind::Dynamic) {
                        if constexpr (Physics::DynamicShape<decltype(shape)>) {
                            const auto body = simulation.CreateDynamicBody(shape, slices.pose, slices.motion);
                            if (!body.HasValue()) return false;
                            if (entities.Attach(created, Components::DynamicBodyComponent {.bodyID = body.Value()}) == nullptr) {
                                simulation.DestroyBody(body.Value());
                                return false;
                            }
                            return true;
                        } else {
                            return false;
                        }
                    }
                    if constexpr (Physics::DynamicShape<decltype(shape)>) {
                        const auto body = simulation.CreateKinematicBody(shape, slices.pose);
                        if (!body.HasValue()) return false;
                        if (entities.Attach(created, Components::KinematicBodyComponent {.bodyID = body.Value()}) == nullptr) {
                            simulation.DestroyBody(body.Value());
                            return false;
                        }
                        return true;
                    } else {
                        return false;
                    }
                };
                bool bodyCreated = false;
                switch (recipe.kind) {
                    case PrimitiveKind::Box: bodyCreated = attachBody(Physics::Box {recipe.halfExtents}); break;
                    case PrimitiveKind::Plane: bodyCreated = attachBody(Physics::Plane {}); break;
                    case PrimitiveKind::Sphere: bodyCreated = attachBody(Physics::Sphere {recipe.radius}); break;
                    case PrimitiveKind::Cylinder: bodyCreated = attachBody(Physics::Cylinder {.halfHeight = recipe.height * 0.5f, .radius = recipe.radius}); break;
                    case PrimitiveKind::Cone: bodyCreated = attachBody(Physics::Cylinder {.halfHeight = recipe.height * 0.5f, .radius = recipe.radius * 0.5f}); break;
                    case PrimitiveKind::Tetrahedron: bodyCreated = entity.body == BodyKind::None; break;
                }
                if (!bodyCreated) {
                    entities.Despawn(created);
                    return std::unexpected(SceneError::EntityCreationFailed);
                }
                bindCachedMaterial(created, std::exchange(pendingCachedMaterial, MaterialID {}));
                instance.entities.push_back(created);
                if (!NameEntity(entities, created, entity.name) || !StampSource(entities, created, entity))
                    return std::unexpected(SceneError::EntityCreationFailed);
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
                        hash, slices.pose, slices.motion, slices.prefabFlags | PrefabSpawnFlags::BoxColliders,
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
    const auto   existingCameras = entities.EntitiesWith<Components::MainCameraTagComponent>();
    ZHLN::Entity cameraEntity    = existingCameras.empty() ? ZHLN::Entity {} : existingCameras.front();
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

auto Validate(const IAssetLibrary* assets, const Document& description) -> std::expected<void, SceneError> {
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

auto Validate(const IAssetLibrary& assets, const Document& description) -> std::expected<void, SceneError> {
    return Validate(&assets, description);
}

auto Instantiate(
    IEntities&           entities,
    IAssetLibrary&       assets,
    IGraphicsDevice&     graphics,
    ISimulation&         simulation,
    const Document&           description,
    IAssetImporters&     importers,
    InstantiateOptions        options,
    ISceneResourceCache* resourceCache
) -> std::expected<Instance, SceneError> {
    return InstantiateImpl(nullptr, entities, &assets, graphics, simulation, description, &importers, options, resourceCache);
}

auto Instantiate(IEngine& engine, const Document& description, IAssetImporters* importers, InstantiateOptions options)
    -> std::expected<Instance, SceneError> {
    IEntities*       entities   = engine.Entities();
    IGraphicsDevice* graphics   = engine.Graphics();
    ISimulation*     simulation = engine.Simulation();
    if (entities == nullptr || graphics == nullptr || simulation == nullptr) {
        return std::unexpected(SceneError::EntityCreationFailed);
    }
    IServiceRegistry* services      = engine.Services();
    const auto        assets        = services != nullptr ? services->Query<IAssetLibrary>() : COM::Ref<IAssetLibrary> {};
    const auto        resourceCache = services != nullptr ? services->Query<ISceneResourceCache>() : COM::Ref<ISceneResourceCache> {};
    return InstantiateImpl(
        &engine, *entities, assets.Get(), *graphics, *simulation, description, importers, options, resourceCache.Get()
    );
}

auto Instantiate(IEngine& engine, const Document& description, IAssetImporters& importers, InstantiateOptions options)
    -> std::expected<Instance, SceneError> {
    return Instantiate(engine, description, &importers, options);
}

auto Extract(const ZHLN::Camera& camera, const GraphicsSettings& gfx, const IEntities& entities, MaterialLookup materials) -> Document {
    return ExtractSnapshot(camera, gfx, entities, materials);
}
auto Extract(IEngine& engine) -> Document {
    const auto* entities = engine.Entities();
    const auto* graphics = engine.Graphics();
    if (entities == nullptr || graphics == nullptr) {
        return {};
    }
    const ZHLN::Entity mainCamera = entities->UniqueEntity<Components::MainCameraTagComponent>();
    const auto*        cam        = mainCamera ? entities->Get<Components::CameraComponent>(mainCamera) : nullptr;
    return Extract(
        cam ? cam->camera : ZHLN::Camera {}, graphics->Settings(), *entities,
        MaterialLookup {graphics, [](const void* ctx, MaterialID id) -> std::optional<MaterialConfig> {
                            const auto material = static_cast<const IGraphicsDevice*>(ctx)->GetMaterial(id);
                            return material.HasValue() ? std::optional<MaterialConfig>(material.Value()) : std::nullopt;
                        }}
    );
}
} // namespace ZHLN::Scene
