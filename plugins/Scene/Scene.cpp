// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Scene.hpp"
#include "SceneExtraction.hpp"
#include "SceneFields.hpp"
#include <Zahlen/COM/IAssetImporter.hpp>
#include <Zahlen/Core/Defer.hpp>
#include <Zahlen/Core/Reflection/Enums.hpp>
#include <Zahlen/ECS/Components.hpp>
#include <Zahlen/Log.hpp>
#include <Zahlen/Math/Angles.hpp>
#include <Zahlen/Math/Camera.hpp>
#include <Zahlen/Math/Transform.hpp>
#include <algorithm>
#include <array>
#include <type_traits>


namespace ZHLN::Scene {

namespace {

struct EntitySpawnSlices {
    COM::SpawnPose           pose {};
    COM::SpawnPhysicsDesc    physics {};
    COM::SpawnVisualOverride visuals {};
    COM::SpawnLightingDesc   lighting {};
    MaterialID               material {};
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
        .physics = {
            .createPhysics = entity.body != BodyKind::None,
            .isStatic      = entity.body != BodyKind::Dynamic,
            .isKinematic   = entity.body == BodyKind::Kinematic,
            .startAsleep   = entity.startsAsleep,
        },
        .visuals = {
            .color     = entity.material.baseColor,
            .roughness = entity.material.roughness,
            .metallic  = entity.material.metallic,
            .drawFlags = entity.drawFlags,
        },
        .lighting = {
            .emissiveVirtualLights = entity.material.emissiveVirtualLights,
        },
    };
}

[[nodiscard]] auto NeedsMaterial(const Material& material) noexcept -> bool {
    return material.emissive.x > 0.0f || material.emissive.y > 0.0f || material.emissive.z > 0.0f;
}

[[nodiscard]] auto BuildMaterial(COM::IGraphicsDevice& gfx, const Material& material) -> std::expected<MaterialID, ErrorCode> {
    const auto result = gfx.CreateMaterial(
        COM::MaterialConfig {
            .baseColor  = {material.baseColor.x, material.baseColor.y, material.baseColor.z, material.baseColor.w},
            .emissive   = {material.emissive.x, material.emissive.y, material.emissive.z},
            .metallic   = material.metallic,
            .roughness  = material.roughness,
            .alphaMode  = material.baseColor.w < 1.0f ? 2U : 0U,
            .alphaBlend = material.baseColor.w < 1.0f,
        }
    );
    return result.HasValue() ? std::expected<MaterialID, ErrorCode>(result.value) : std::unexpected(result.error);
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

[[nodiscard]] auto ValidateStructure(const Document& description) -> std::expected<void, ErrorCode> {
    for (const auto& entity: description.entities) {
        if (static_cast<uint8_t>(entity.shape) > static_cast<uint8_t>(ShapeKind::Cone) ||
            static_cast<uint8_t>(entity.body) > static_cast<uint8_t>(BodyKind::Kinematic))
            return std::unexpected(COM::Error::InvalidArgument);
        if ((entity.shape == ShapeKind::Sphere || entity.shape == ShapeKind::Cylinder || entity.shape == ShapeKind::Cone) &&
            (!std::isfinite(entity.extent) || entity.extent <= 0 || !std::isfinite(entity.halfExtents.y) || entity.halfExtents.y <= 0))
            return std::unexpected(COM::Error::InvalidArgument);
    }
    for (const auto& light: description.lights)
        if (!Reflect::StringToEnum<LightType>(light.type))
            return std::unexpected(Error::UnknownLightType);
    return {};
}

[[nodiscard]] auto EnsurePrefabsLoaded(
    COM::IAssetLibrary&       assets,
    const Document&           description,
    const InstantiateOptions& options
) -> std::expected<void, ErrorCode> {
    for (const auto& entity: description.entities) {
        if (entity.shape != ShapeKind::Prefab)
            continue;
        if (entity.source.empty())
            return std::unexpected(Error::PrefabNotFound);
        const COM::StringView sourceView(entity.source);
        const auto            existing = assets.DescribePrefab(assets.PrefabHash(sourceView));
        if (existing.HasValue() && existing.value.gpuResourcesReady)
            continue;

        COM::Result<uint64_t> loaded =
            options.buildBLAS
                ? assets.LoadPrefab(sourceView)
                : assets.LoadPrefab(sourceView, COM::AssetImportOptions {.buildBLAS = false, .buildColliders = true});
        if (!options.buildBLAS && !loaded.HasValue() && loaded.error == ErrorCode(COM::Error::UnsupportedExtension)) {
            loaded = assets.LoadPrefab(sourceView);
        }
        if (!loaded.HasValue())
            return std::unexpected(Error::PrefabNotFound);
        const auto loadedInfo = assets.DescribePrefab(loaded.value);
        if (!loadedInfo.HasValue() || !loadedInfo.value.gpuResourcesReady)
            return std::unexpected(Error::PrefabNotFound);
    }
    return {};
}

} // namespace

auto Validate(const COM::IAssetLibrary& assets, const Document& description) -> std::expected<void, ErrorCode> {
    if (const auto structure = ValidateStructure(description); !structure)
        return structure;
    for (const auto& entity: description.entities) {
        if (entity.shape == ShapeKind::Prefab) {
            const auto info = assets.DescribePrefab(assets.PrefabHash(COM::StringView(entity.source)));
            if (!info.HasValue() || !info.value.gpuResourcesReady)
                return std::unexpected(Error::PrefabNotFound);
        }
    }
    return {};
}

auto Instantiate(
    COM::IEntities&       entities,
    COM::IAssetLibrary&   assets,
    COM::IGraphicsDevice& graphics,
    COM::ISimulation&     simulation,
    const Document&          description,
    InstantiateOptions    options
) -> std::expected<Instance, ErrorCode> {
    Instance instance;
    instance.entities.reserve(description.entities.size());
    instance.lights.reserve(description.lights.size());

    if (const auto structure = ValidateStructure(description); !structure)
        return std::unexpected(structure.error());
    if (const auto prefabs = EnsurePrefabsLoaded(assets, description, options); !prefabs)
        return std::unexpected(prefabs.error());
    if (const auto valid = Validate(assets, description); !valid)
        return std::unexpected(valid.error());
    bool                     committed = false;
    std::vector<MaterialID>  createdMaterials;
    defer rollback([&] {
        if (!committed) {
            for (auto e: instance.entities)
                entities.Despawn(e);
            for (auto e: instance.lights)
                entities.Despawn(e);
            for (auto m: createdMaterials)
                graphics.UnregisterMaterial(m);
        }
    });
    for (const Entity& entity: description.entities) {
        EntitySpawnSlices slices = MakeSpawnSlices(entity);

        if (NeedsMaterial(entity.material) || entity.shape == ShapeKind::Box || entity.shape == ShapeKind::Plane) {
            auto material = BuildMaterial(graphics, entity.material);
            if (!material) {
                return std::unexpected(Error::MaterialCreationFailed);
            }
            createdMaterials.push_back(*material);
            slices.material = *material;
        }

        switch (entity.shape) {
            case ShapeKind::Box: {
                const auto spawned = assets.SpawnPrimitive(
                    COM::InChain(
                        COM::BoxMeshDesc {entity.halfExtents, entity.material.baseColor},
                        slices.pose, slices.physics, slices.visuals, slices.material,
                        COM::MeshBuildOptions {.buildBLAS = options.buildBLAS}
                    )
                );
                if (!spawned.HasValue())
                    return std::unexpected(spawned.error);
                const ZHLN::Entity created = spawned.value;
                if (created == ZHLN::Entity {})
                    return std::unexpected(Error::EntityCreationFailed);
                instance.entities.push_back(created);
                if (!NameEntity(entities, created, entity.name) || !StampSource(entities, created, entity))
                    return std::unexpected(Error::EntityCreationFailed);
                entities.Patch<Components::MeshComponent>(created, [&](auto& mesh) { mesh.flags = mesh.flags | entity.drawFlags; });
                break;
            }
            case ShapeKind::Plane: {
                const auto spawned = assets.SpawnPrimitive(
                    COM::InChain(
                        COM::PlaneMeshDesc {entity.extent, entity.material.baseColor},
                        slices.pose, slices.physics, slices.visuals, slices.material,
                        COM::MeshBuildOptions {.buildBLAS = options.buildBLAS}
                    )
                );
                if (!spawned.HasValue())
                    return std::unexpected(spawned.error);
                const ZHLN::Entity created = spawned.value;
                if (created == ZHLN::Entity {})
                    return std::unexpected(Error::EntityCreationFailed);
                instance.entities.push_back(created);
                if (!NameEntity(entities, created, entity.name) || !StampSource(entities, created, entity))
                    return std::unexpected(Error::EntityCreationFailed);
                entities.Patch<Components::MeshComponent>(created, [&](auto& mesh) { mesh.flags = mesh.flags | entity.drawFlags; });
                break;
            }
            case ShapeKind::Sphere:
            case ShapeKind::Cylinder:
            case ShapeKind::Cone: {
                COM::Result<ZHLN::Entity>   spawned = COM::Error::InvalidArgument;
                const COM::MeshBuildOptions build {.buildBLAS = options.buildBLAS};
                if (entity.shape == ShapeKind::Sphere)
                    spawned = assets.SpawnPrimitive(
                        COM::InChain(
                            COM::SphereMeshDesc {.radius = entity.extent, .color = entity.material.baseColor},
                            slices.pose, slices.physics, slices.visuals, slices.material, build
                        )
                    );
                else if (entity.shape == ShapeKind::Cylinder)
                    spawned = assets.SpawnPrimitive(
                        COM::InChain(
                            COM::CylinderMeshDesc {.radius = entity.extent, .height = entity.halfExtents.y * 2, .color = entity.material.baseColor},
                            slices.pose, slices.physics, slices.visuals, slices.material, build
                        )
                    );
                else
                    spawned = assets.SpawnPrimitive(
                        COM::InChain(
                            COM::ConeMeshDesc {.radius = entity.extent, .height = entity.halfExtents.y * 2, .color = entity.material.baseColor},
                            slices.pose, slices.physics, slices.visuals, slices.material, build
                        )
                    );
                if (!spawned.HasValue())
                    return std::unexpected(spawned.error);
                if (spawned.value == ZHLN::Entity {})
                    return std::unexpected(Error::EntityCreationFailed);
                instance.entities.push_back(spawned.value);
                if (!NameEntity(entities, spawned.value, entity.name) || !StampSource(entities, spawned.value, entity))
                    return std::unexpected(Error::EntityCreationFailed);
                entities.Patch<Components::MeshComponent>(spawned.value, [&](auto& mesh) { mesh.flags = mesh.flags | entity.drawFlags; });
                break;
            }
            case ShapeKind::Prefab: {
                // Kinematic prefab entities (BSP doors/buttons) have their root
                // transform driven per-frame by gameplay systems; per-part
                // bodies could never follow. Instantiate the visuals without
                // physics and hang a single kinematic box collider on the root.
                const bool kinematicRootCollider = (entity.body == BodyKind::Kinematic);
                if (kinematicRootCollider) {
                    slices.physics.createPhysics = false;
                }

                const auto hash     = assets.PrefabHash(COM::StringView(entity.source));
                auto       partsExp = assets.Instantiate(hash, slices.pose, slices.physics, slices.visuals, slices.lighting, slices.material);
                if (!partsExp.has_value() || partsExp->empty())
                    return std::unexpected(Error::PrefabNotFound);
                auto&      parts    = *partsExp;
                const auto recorded = static_cast<uint32_t>(parts.size());
                instance.entities.insert(instance.entities.end(), parts.begin(), parts.end());
                if (!NameEntity(entities, parts[0], entity.name) || !StampSource(entities, parts[0], entity))
                    return std::unexpected(Error::EntityCreationFailed);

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
                    if (const auto bounds = assets.GetPrefabBounds(hash); bounds.HasValue() && bounds.value.hasParts) {
                        half = (bounds.value.max - bounds.value.min) * 0.5f *
                               std::max({slices.pose.scale.x, slices.pose.scale.y, slices.pose.scale.z});
                    }
                    half = {std::max(half.x, 0.05f), std::max(half.y, 0.05f), std::max(half.z, 0.05f)};

                    const auto body = simulation.CreateBody(
                        Physics::Box {half},
                        Physics::KinematicBody {.position = slices.pose.position, .rotation = slices.pose.rotation},
                        Physics::CollisionFilter {.category = slices.physics.category, .mask = slices.physics.mask}
                    );
                    if (!body.HasValue())
                        return std::unexpected(body.error);
                    entities.Attach(parts[0], Components::KinematicBodyComponent {.bodyID = body.value});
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
                    return std::unexpected(Error::EntityCreationFailed);
                instance.entities.push_back(created);
                if (!NameEntity(entities, created, entity.name) || !StampSource(entities, created, entity))
                    return std::unexpected(Error::EntityCreationFailed);
                entities.Patch<Components::MeshComponent>(created, [&](auto& mesh) { mesh.flags = mesh.flags | entity.drawFlags; });
                break;
            }
        }
    }

    for (const Light& light: description.lights) {
        const auto type = ZHLN::Reflect::StringToEnum<LightType>(light.type);
        if (!type) {
            return std::unexpected(Error::UnknownLightType);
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
            return std::unexpected(Error::EntityCreationFailed);
        instance.lights.push_back(created);
    }

    // Ensure a main camera entity exists in the world, creating one when a
    // caller despawned it before instantiating this description.
    const auto camera       = entities.SingletonEntity<Components::MainCameraTagComponent>();
    ZHLN::Entity     cameraEntity = camera.HasValue() ? camera.value : ZHLN::Entity {};
    if (cameraEntity == ZHLN::Entity {}) {
        cameraEntity = entities.Spawn(Components::MainCameraTagComponent {}, Components::CameraComponent {});
    }
    if (cameraEntity == ZHLN::Entity {})
        return std::unexpected(Error::EntityCreationFailed);
    if (!entities.Get<Components::CameraComponent>(cameraEntity) && !entities.Attach(cameraEntity, Components::CameraComponent {}))
        return std::unexpected(Error::EntityCreationFailed);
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
        GraphicsSettings gfx = graphics.Settings().ValueOr(GraphicsSettings {});
        CopySharedFields(gfx.post, environment);
        CopySharedFields(gfx.environment, environment);
        gfx.rayTracing.enableReflections = environment.enableRTR;
        (void)graphics.ApplySettings(gfx);
    }

    committed = true;
    return instance;
}

auto Instantiate(COM::IEngine& engine, const Document& description, InstantiateOptions options) -> std::expected<Instance, ErrorCode> {
    return Instantiate(*engine.Entities(), *engine.Assets(), *engine.Graphics(), *engine.Simulation(), description, options);
}
auto Extract(const ZHLN::Camera& camera, const GraphicsSettings& gfx, const COM::IEntities& entities, MaterialLookup materials) -> Document {
    return ExtractSnapshot(camera, gfx, entities, materials);
}
auto Extract(COM::IEngine& engine) -> Document {
    const auto  mainCamera = engine.Entities()->SingletonEntity<Components::MainCameraTagComponent>();
    const auto* cam        = mainCamera.HasValue() ? engine.Entities()->Get<Components::CameraComponent>(mainCamera.value) : nullptr;
    const auto* graphics   = engine.Graphics();
    return Extract(
        cam ? cam->camera : ZHLN::Camera {}, graphics->Settings().ValueOr(GraphicsSettings {}), *engine.Entities(),
        MaterialLookup {graphics, [](const void* ctx, MaterialID id) -> std::optional<COM::MaterialConfig> {
                            const auto material = static_cast<const COM::IGraphicsDevice*>(ctx)->FindMaterial(id);
                            return material.HasValue() ? std::optional<COM::MaterialConfig>(material.value) : std::nullopt;
                        }}
    );
}
} // namespace ZHLN::Scene
