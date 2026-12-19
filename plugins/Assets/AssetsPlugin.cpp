// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Library.hpp"
#include "EnvironmentSync.hpp"
#include "SceneResourceCache.hpp"
#include "TextureCache.hpp"

#include <Zahlen/ECS/Systems.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/Physics/Shapes.hpp>
#include <Zahlen/COM/IAssetLibrary.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IPlugin.hpp>
#include <Zahlen/COM/ISceneResourceCache.hpp>
#include <Zahlen/COM/IServiceRegistry.hpp>
#include <Zahlen/COM/ITextureCache.hpp>
#include <Zahlen/COM/ILogger.hpp>
#include <Zahlen/Common.h>
#include <Zahlen/Core/COM/Contract.hpp>
#include <Zahlen/Core/COM/Ref.hpp>
#include <Zahlen/Core/Reflection/EnumFormat.hpp>
#include <new>
#include <string_view>

namespace {

using namespace ZHLN;

inline constexpr std::string_view kPluginLog {"Assets"};


// Deferred primitive resolution: entities carrying a PrimitiveRecipeComponent
// intent get their mesh/material from the cache, their requested physics
// body, and the entity-bound binding component, all through Commands. Runs
// in PrePhysics so a body created here feeds the same frame's substeps; an
// intent whose acquire fails simply stays pending for a later frame.
void ResolvePrimitiveAssets(
    Query<const Components::TransformComponent&, const PrimitiveRecipeComponent&, Without<Components::MeshComponent>> pending,
    Res<ISceneResourceCache> cache, Commands commands, Simulation simulation
) {
    if (!cache) {
        return;
    }
    ISceneResourceCache& resources = *cache;
    pending.Each([&](Entity entity, const Components::TransformComponent& transform, const PrimitiveRecipeComponent& intent) {
        auto mesh = resources.AcquirePrimitive(intent.recipe);
        if (!mesh.HasValue()) {
            return;
        }
        auto material = resources.AcquireMaterial(intent.material);
        if (!material.HasValue()) {
            resources.ReleaseMesh(mesh.Value().key);
            return;
        }
        if (!resources.BindEntity(entity, mesh.Value().key, material.Value()).HasValue()) {
            resources.ReleaseMesh(mesh.Value().key);
            resources.ReleaseMaterial(material.Value());
            return;
        }
        commands.Attach(entity, Components::MeshComponent {
            .buffers       = mesh.Value().buffers,
            .materialAsset = material.Value(),
            .cullRadius    = mesh.Value().boundsRadius,
            .flags         = intent.drawFlags,
        });
        commands.Attach(entity, Components::PBRComponent {
            .roughness = intent.material.roughness, .metallic = intent.material.metallic
        });

        if (intent.body != SpawnBody::None && simulation.Get() != nullptr) {
            ISimulation& physics = *simulation.Get();
            const Physics::Pose pose {
                .position = transform.position.Cast<double>(), .rotation = transform.rotation, .scale = transform.scale
            };
            auto withShape = [&](auto shape) {
                using Shape = std::remove_cvref_t<decltype(shape)>;
                switch (intent.body) {
                    case SpawnBody::Static: {
                        if (auto created = physics.CreateStaticBody(shape, pose); created.HasValue()) {
                            commands.Attach(entity, Components::StaticBodyComponent {.bodyID = created.Value()});
                        }
                        break;
                    }
                    case SpawnBody::Sensor: {
                        if (auto created = physics.CreateStaticBody(shape, pose, Physics::Sensor {}); created.HasValue()) {
                            commands.Attach(entity, Components::StaticBodyComponent {.bodyID = created.Value()});
                        }
                        break;
                    }
                    case SpawnBody::Dynamic: {
                        // Plane is not a DynamicShape: never instantiate
                        // the dynamic/kinematic creation calls for it.
                        if constexpr (!std::is_same_v<Shape, Physics::Plane>) {
                            if (auto created = physics.CreateDynamicBody(shape, pose, intent.motion); created.HasValue()) {
                                commands.Attach(entity, Components::DynamicBodyComponent {.bodyID = created.Value()});
                            }
                        }
                        break;
                    }
                    case SpawnBody::Kinematic: {
                        if constexpr (!std::is_same_v<Shape, Physics::Plane>) {
                            if (auto created = physics.CreateKinematicBody(shape, pose); created.HasValue()) {
                                commands.Attach(entity, Components::KinematicBodyComponent {.bodyID = created.Value()});
                            }
                        }
                        break;
                    }
                    case SpawnBody::None:
                        break;
                }
            };
            switch (intent.recipe.kind) {
                case PrimitiveKind::Box:      withShape(Physics::Box {.halfExtents = intent.recipe.halfExtents}); break;
                case PrimitiveKind::Sphere:   withShape(Physics::Sphere {.radius = intent.recipe.radius}); break;
                case PrimitiveKind::Cylinder: withShape(Physics::Cylinder {.halfHeight = intent.recipe.height * 0.5f, .radius = intent.recipe.radius}); break;
                case PrimitiveKind::Plane:
                    if (intent.body == SpawnBody::Static || intent.body == SpawnBody::Sensor) {
                        withShape(Physics::Plane {});
                    }
                    break;
                case PrimitiveKind::Cone:
                case PrimitiveKind::Tetrahedron:
                    break;
            }
        }
        commands.Detach<PrimitiveRecipeComponent>(entity);
    });
}

class AssetsPlugin final: public COM::Implements<AssetsPlugin, IAppLayer> {
  public:
    AssetsPlugin() noexcept = default;

    auto OnStart(IEngine* engine) noexcept -> COM::Result<void> override {
        if (engine == nullptr || engine->Services() == nullptr) {
            return COM::Error::NullArgument;
        }

        // Reuse an already-published library/cache if the host composition
        // (App) installed the services first;
        // otherwise create and own both services for the lifetime of this plugin.
        if (!engine->Services()->Query<IAssetLibrary>()) {
            auto library = Assets::CreateAssetLibrary(*engine);
            if (!library) {
                return COM::Error::AllocationFailed;
            }
            const auto reg = engine->Services()->Register<IAssetLibrary>(library.Get(), this);
            if (!reg.HasValue()) {
                ILogger::Error(engine->Logger(), WireLogChannel {kPluginLog},
                    "Failed to register IAssetLibrary service: {}", COM::FormatError(reg.Error())
                );
                return COM::Error::SubsystemFailure;
            }
            _library = std::move(library);
        }

        if (!engine->Services()->Query<ISceneResourceCache>()) {
            auto cache = Assets::CreateSceneResourceCache(*engine);
            if (!cache) {
                OnStop(engine);
                return COM::Error::AllocationFailed;
            }
            const auto reg = engine->Services()->Register<ISceneResourceCache>(cache.Get(), this);
            if (!reg.HasValue()) {
                ILogger::Error(engine->Logger(), WireLogChannel {kPluginLog},
                    "Failed to register ISceneResourceCache service: {}", COM::FormatError(reg.Error())
                );
                cache->ClearCache();
                OnStop(engine);
                return COM::Error::SubsystemFailure;
            }
            _cache = std::move(cache);
        }

        if (!engine->Services()->Query<ITextureCache>()) {
            auto textures = Assets::CreateTextureCache(*engine);
            if (!textures) {
                OnStop(engine);
                return COM::Error::AllocationFailed;
            }
            const auto reg = engine->Services()->Register<ITextureCache>(textures.Get(), this);
            if (!reg.HasValue()) {
                ILogger::Error(engine->Logger(), WireLogChannel {kPluginLog},
                    "Failed to register ITextureCache service: {}", COM::FormatError(reg.Error())
                );
                textures->ClearCache();
                OnStop(engine);
                return COM::Error::SubsystemFailure;
            }
            _textures = std::move(textures);
        }

        // Deferred primitive resolution lives here, with the cache it
        // consumes: entities carrying a PrimitiveRecipeComponent intent
        // are resolved in PrePhysics whenever this plugin is running.
        if (auto* scheduler = engine->Scheduler(); scheduler != nullptr) {
            scheduler->UnregisterOwner(this);
            auto resolved = AddSystem<&ResolvePrimitiveAssets>(*scheduler, System::Stage::PrePhysics, this);
            if (!resolved.has_value()) {
                OnStop(engine);
                return COM::Error::SubsystemFailure;
            }
        }

        return COM::Success;
    }

    auto OnTick(IEngine*, float) noexcept -> COM::Result<void> override {
        return COM::Success;
    }

    auto OnBeforeRender(IEngine* engine, float) noexcept -> COM::Result<void> override {
        if (engine == nullptr) {
            return COM::Success;
        }
        if (const auto library = _library ? _library : engine->Services()->Query<IAssetLibrary>()) {
            const auto synced = Assets::SyncEnvironment(*engine, *library);
            if (!synced.HasValue()) {
                ILogger::Warn(engine->Logger(), WireLogChannel {kPluginLog},
                    "Environment synchronization failed: {}", COM::FormatError(synced.Error())
                );
            }
        }
        return COM::Success;
    }

    auto OnAfterTick(IEngine*, float) noexcept -> COM::Result<void> override {
        return COM::Success;
    }

    void OnStop(IEngine* engine) noexcept override {
        if (engine != nullptr) {
            if (auto* scheduler = engine->Scheduler()) scheduler->UnregisterOwner(this);
            if (auto* services = engine->Services()) services->UnregisterOwner(this);
        }
        if (_textures) {
            _textures->ClearCache();
            _textures = {};
        }
        if (_cache) {
            _cache->ClearCache();
            _cache = {};
        }
        if (_library) {
            _library->ClearCache();
            _library = {};
        }
    }

  private:
    COM::Ref<IAssetLibrary>       _library {};
    COM::Ref<ISceneResourceCache> _cache {};
    COM::Ref<ITextureCache>       _textures {};
};

} // namespace

namespace ZHLN::COM {

ZHLN_EXPORT auto CreateAppLayerRaw(const ChainInNode* config) noexcept -> Result<IAppLayer*> {
    if (config != nullptr) {
        return config->data == nullptr ? Error::NullArgument : Error::UnsupportedExtension;
    }
    auto* instance = new (std::nothrow) AssetsPlugin();
    if (instance == nullptr) {
        return Error::AllocationFailed;
    }
    return static_cast<IAppLayer*>(instance);
}

} // namespace ZHLN::COM

template <>
ZHLN_EXPORT void ZHLN::COM::EntryPointWitness<&ZHLN::COM::CreateAppLayerRaw>::Seal() noexcept {}
