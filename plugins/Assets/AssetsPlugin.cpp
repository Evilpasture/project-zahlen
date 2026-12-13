// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "AssetLibrary.hpp"
#include "EnvironmentSync.hpp"
#include "SceneResourceCache.hpp"
#include "TextureCache.hpp"

#include <Zahlen/COM/ScopedService.hpp>
#include <Zahlen/ECS/ScopedSystem.hpp>
#include <Zahlen/ECS/Systems.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/Physics/PhysicsShapes.hpp>
#include <Zahlen/COM/IAssetLibrary.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IPlugin.hpp>
#include <Zahlen/COM/ISceneResourceCache.hpp>
#include <Zahlen/COM/IServiceRegistry.hpp>
#include <Zahlen/COM/ITextureCache.hpp>
#include <Zahlen/COM/LoggerView.hpp>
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
        commands.Attach(entity, Components::MeshComponent {
            .buffers       = mesh.Value().buffers,
            .materialAsset = material.Value(),
            .cullRadius    = mesh.Value().boundsRadius,
            .flags         = intent.drawFlags,
        });
        commands.Attach(entity, Components::PBRComponent {
            .roughness = intent.material.roughness, .metallic = intent.material.metallic
        });
        commands.Attach(entity, AssetResourceBindingComponent {
            .meshKey = mesh.Value().key, .materialKey = material.Value()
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
            const auto reg = _libraryRegistration.Register<IAssetLibrary>(*engine->Services(), library.Get());
            if (!reg.HasValue()) {
                LoggerView {engine->Logger(), kPluginLog}.Error(
                    "Failed to register IAssetLibrary service: {}", COM::FormatError(reg.Error())
                );
                return COM::Error::SubsystemFailure;
            }
            _library = std::move(library);
        }

        if (!engine->Services()->Query<ISceneResourceCache>()) {
            auto cache = Assets::CreateSceneResourceCache(*engine);
            if (!cache) {
                _libraryRegistration.Reset();
                if (_library) {
                    _library->ClearCache();
                    _library = {};
                }
                return COM::Error::AllocationFailed;
            }
            const auto reg = _cacheRegistration.Register<ISceneResourceCache>(*engine->Services(), cache.Get());
            if (!reg.HasValue()) {
                LoggerView {engine->Logger(), kPluginLog}.Error(
                    "Failed to register ISceneResourceCache service: {}", COM::FormatError(reg.Error())
                );
                cache->ClearCache();
                _libraryRegistration.Reset();
                if (_library) {
                    _library->ClearCache();
                    _library = {};
                }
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
            const auto reg = _textureRegistration.Register<ITextureCache>(*engine->Services(), textures.Get());
            if (!reg.HasValue()) {
                LoggerView {engine->Logger(), kPluginLog}.Error(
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
        _resolutionSystem.Reset();
        if (auto* scheduler = engine->Scheduler(); scheduler != nullptr) {
            auto resolved = AddSystem<&ResolvePrimitiveAssets>(*scheduler, System::Stage::PrePhysics);
            if (!resolved.has_value()) {
                OnStop(engine);
                return COM::Error::SubsystemFailure;
            }
            _resolutionSystem = std::move(resolved.value());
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
        if (const auto textures = _textures ? _textures : engine->Services()->Query<ITextureCache>()) {
            textures->SyncDevice();
        }
        if (const auto cache = _cache ? _cache : engine->Services()->Query<ISceneResourceCache>()) {
            const auto syncedCache = cache->SyncDevice();
            if (!syncedCache.HasValue()) {
                LoggerView {engine->Logger(), kPluginLog}.Warn(
                    "Scene resource cache device sync failed: {}", COM::FormatError(syncedCache.Error())
                );
            }
        }
        if (const auto library = _library ? _library : engine->Services()->Query<IAssetLibrary>()) {
            const auto synced = Assets::SyncEnvironment(*engine, *library);
            if (!synced.HasValue()) {
                LoggerView {engine->Logger(), kPluginLog}.Warn(
                    "Environment synchronization failed: {}", COM::FormatError(synced.Error())
                );
            }
        }
        return COM::Success;
    }

    auto OnAfterTick(IEngine*, float) noexcept -> COM::Result<void> override {
        return COM::Success;
    }

    void OnStop(IEngine*) noexcept override {
        _resolutionSystem.Reset();
        _textureRegistration.Reset();
        if (_textures) {
            _textures->ClearCache();
            _textures = {};
        }
        _cacheRegistration.Reset();
        if (_cache) {
            _cache->ClearCache();
            _cache = {};
        }
        _libraryRegistration.Reset();
        if (_library) {
            _library->ClearCache();
            _library = {};
        }
    }

  private:
    COM::Ref<IAssetLibrary>       _library {};
    ScopedService                      _libraryRegistration {};
    COM::Ref<ISceneResourceCache> _cache {};
    ScopedService                      _cacheRegistration {};
    COM::Ref<ITextureCache>       _textures {};
    ScopedService                      _textureRegistration {};
    ScopedSystem                       _resolutionSystem {};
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
