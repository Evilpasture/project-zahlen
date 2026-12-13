// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Explosion.hpp"
#include "ExplosionPolicy.hpp"

#include <Zahlen/Render/GeometryPrimitives.hpp>
#include <Zahlen/Render/MeshUpload.hpp>
#include <Zahlen/Render/ResourceScope.hpp>
#include <Zahlen/COM/IAudioDevice.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/IEntityLifecycle.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/COM/ISceneResourceCache.hpp>
#include <Zahlen/COM/IServiceRegistry.hpp>
#include <Zahlen/Core/COM/Ref.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <array>
#include <string>

namespace ZHLN::Explosion {
namespace {
constexpr PrimitiveRecipe kDebrisBoxRecipe = PrimitiveRecipe::Box(FVec3 {0.5f, 0.5f, 0.5f});

[[nodiscard]] auto ContainsEntity(COM::Span<const Entity> span, Entity target) noexcept -> bool {
    for (size_t i = 0; i < span.size; ++i) {
        if (span.data[i] == target) {
            return true;
        }
    }
    return false;
}

[[nodiscard]] auto QueryCache(IEngine& engine) noexcept -> COM::Ref<ISceneResourceCache> {
    if (auto* services = engine.Services(); services != nullptr) {
        return services->Query<ISceneResourceCache>();
    }
    return {};
}
} // namespace

struct System::Impl {
    struct Emitter {
        Entity    entity, debris;
        Component particles;
    };
    struct Crater {
        Entity               entity;
        CraterDecalComponent info;
    };

    COM::Ref<IEngine> engine;
    std::vector<Emitter>   emitters;
    std::vector<Crater>    craters;
    Policy                 policy;
    Entity                 resources {};
    MaterialID             materialID {};
    ResourceScope          textureScope {};
    ResourceScope          fallbackDebrisScope {};
    MeshBuffers            fallbackDebrisMesh {};
    uint64_t               cleanupToken    = 0;
    uint64_t               deviceLostToken = 0;
    std::mt19937           rng {std::random_device {}()};

    static void OnCleanupThunk(void* userdata, COM::Span<const Entity> pendingDestroy, bool clearAll) noexcept {
        if (userdata != nullptr) {
            static_cast<Impl*>(userdata)->OnCleanup(pendingDestroy, clearAll);
        }
    }

    static void OnDeviceLostThunk(void* userdata) noexcept {
        if (userdata != nullptr) {
            auto* self = static_cast<Impl*>(userdata);
            if (!self->engine) {
                return;
            }
            if (!self->emitters.empty() || !self->craters.empty() || self->resources != Entity {}) {
                (void)self->Ensure();
            } else {
                self->DropSharedGPU();
            }
        }
    }

    void AttachHooks() noexcept {
        if (!engine) {
            return;
        }
        if (cleanupToken == 0) {
            if (auto lifecycle = COM::Ref<IEntityLifecycle>::Adopt(engine->Query<IEntityLifecycle>())) {
                if (const auto tok = lifecycle->AddCleanupCallback(&Impl::OnCleanupThunk, this); tok.HasValue()) {
                    cleanupToken = tok.Value();
                }
            }
        }
        if (deviceLostToken == 0) {
            if (const auto tok = engine->Graphics()->AddDeviceLostCallback(&Impl::OnDeviceLostThunk, this); tok.HasValue()) {
                deviceLostToken = tok.Value();
            }
        }
    }

    void DetachHooks() noexcept {
        if (!engine) {
            cleanupToken    = 0;
            deviceLostToken = 0;
            return;
        }
        if (cleanupToken != 0) {
            if (auto lifecycle = COM::Ref<IEntityLifecycle>::Adopt(engine->Query<IEntityLifecycle>())) {
                lifecycle->RemoveCleanupCallback(cleanupToken);
            }
            cleanupToken = 0;
        }
        if (deviceLostToken != 0) {
            engine->Graphics()->RemoveDeviceLostCallback(deviceLostToken);
            deviceLostToken = 0;
        }
    }

    auto Textures() {
        return std::array<TextureID*, 6> {&policy.s_FireTexID,    &policy.s_SoilTexID,   &policy.s_ShockwaveTexID,
                                          &policy.s_GroundRingID, &policy.s_CraterTexID, &policy.s_CraterNormalTexID};
    }

    void DropSharedGPU() noexcept {
        textureScope.Reset();
        fallbackDebrisScope.Reset();
        fallbackDebrisMesh = {};
        for (auto* texture: Textures()) {
            *texture = TextureID {};
        }
    }

    void OnCleanup(COM::Span<const Entity> pendingDestroy, bool clearAll) noexcept {
        if (clearAll) {
            // SceneCleanupSystem::ClearAll wipes every entity; drop bookkeeping
            // and release non-entity textures/material/fallback mesh now. Any
            // cached debris box leases on debris entities are freed by
            // ISceneResourceCache's own cleanup callback.
            emitters.clear();
            craters.clear();
            resources = Entity {};
            DropSharedGPU();
            if (engine && materialID.IsValid()) {
                engine->Graphics()->UnregisterMaterial(materialID);
            }
            materialID = MaterialID {};
            return;
        }
        std::erase_if(emitters, [&](const Emitter& emitter) {
            return ContainsEntity(pendingDestroy, emitter.entity);
        });
        std::erase_if(craters, [&](const Crater& crater) {
            return ContainsEntity(pendingDestroy, crater.entity);
        });
        if (resources != Entity {} && ContainsEntity(pendingDestroy, resources)) {
            resources = Entity {};
            DropSharedGPU();
            if (engine && materialID.IsValid()) {
                engine->Graphics()->UnregisterMaterial(materialID);
            }
            materialID = MaterialID {};
        }
    }

    auto EnsureFallbackDebrisMesh() -> std::expected<MeshBuffers, COM::Error> {
        if (!fallbackDebrisScope.MatchesDevice()) {
            fallbackDebrisScope.Reset(*engine->Graphics());
            fallbackDebrisMesh = {};
        }
        if (!fallbackDebrisMesh.Valid()) {
            const auto geometry = GeometryPrimitives::MakeBox(FVec3 {0.5f, 0.5f, 0.5f});
            const auto uploaded = MeshUpload::Upload(
                *engine->Graphics(),
                MeshUpload::Streams::From(geometry.positions, geometry.indices, geometry.tangentFrames, geometry.surfaces)
            );
            if (!uploaded.HasValue()) {
                return std::unexpected(uploaded.Error());
            }
            fallbackDebrisMesh = uploaded.Value();
            (void)fallbackDebrisScope.Track(fallbackDebrisMesh);
        }
        return fallbackDebrisMesh;
    }

    auto Ensure() -> std::expected<void, COM::Error> {
        auto& entities = *engine->Entities();
        auto& graphics = *engine->Graphics();
        if (!entities.IsAlive(resources) || entities.Get<Components::PendingDestroy>(resources)) {
            DropSharedGPU();
            if (materialID.IsValid()) {
                graphics.UnregisterMaterial(materialID);
            }
            resources = entities.Spawn(Components::NameComponent {.name = String64("HostExplosionResources")});
            if (resources == Entity {})
                return std::unexpected(COM::Error::InvalidArgument);
            auto id    = std::to_string(resources.index) + "_" + std::to_string(resources.generation);
            materialID = HashMaterialID("host_explosion_material_" + id);
        }
        if (!textureScope.MatchesDevice()) {
            DropSharedGPU();
            textureScope.Reset(*engine->Graphics());
        }
        auto textures   = Textures();
        using Generator = std::vector<uint32_t> (*)(uint32_t);
        const std::array<Generator, 6> generators {GenerateFireTexture,       GenerateSoilTexture,   GenerateShockwaveRingTexture,
                                                   GenerateGroundRingTexture, GenerateCraterTexture, GenerateCraterNormalTexture};
        for (size_t i = 0; i < textures.size(); ++i) {
            if (*textures[i] != TextureID {})
                continue;
            uint32_t size   = (i == 2 || i == 3) ? 512 : 256;
            auto     pixels = generators[i](size);
            auto     built  = graphics.CreateTexture(
                {size, size}, pixels, i != 5 ? TextureFormat::RGBA8_SRGB : TextureFormat::RGBA8_UNorm
            );
            if (!built.HasValue()) {
                textureScope.Reset(*engine->Graphics());
                for (auto* t: textures) {
                    *t = TextureID {};
                }
                return std::unexpected(built.Error());
            }
            *textures[i] = textureScope.Track(built.Value());
        }
        if (!graphics.GetMaterial(materialID).HasValue()) {
            MaterialConfig desc = MaterialConfig::Basic();
            desc.roughness           = .94f;
            desc.baseColor           = {.28f, .22f, .16f, 1};
            const auto registered    = graphics.RegisterMaterial(materialID, desc);
            if (!registered.HasValue())
                return std::unexpected(registered.Error());
        }

        const auto cache = QueryCache(*engine);
        if (cache) {
            (void)cache->SyncDevice();
        }
        for (auto& crater: craters) {
            if (auto* decal = entities.Get<Components::DecalComponent>(crater.entity)) {
                decal->albedoMap = policy.s_CraterTexID;
                decal->normalMap = policy.s_CraterNormalTexID;
            }
        }
        for (auto& emitter: emitters) {
            if (emitter.debris == Entity {}) {
                continue;
            }
            auto* meshEmitter = entities.Get<Components::MeshParticleEmitterComponent>(emitter.debris);
            if (meshEmitter == nullptr) {
                continue;
            }
            meshEmitter->materialAsset = materialID;
            // Entities backed by ISceneResourceCache already had their buffers
            // patched by cache->SyncDevice(). Only fill un-cached fallback emitters.
            if (!meshEmitter->buffers.Valid() && !entities.Get<AssetResourceBindingComponent>(emitter.debris)) {
                auto fb = EnsureFallbackDebrisMesh();
                if (!fb) {
                    return std::unexpected(fb.error());
                }
                meshEmitter->buffers = *fb;
            }
        }
        return {};
    }

    auto SpawnCrater(Component& exp) -> std::expected<void, COM::Error> {
        auto  yaw      = Quat::FromAxisAngle(FVec3::UnitY(), RadF {Hash31(exp.origin) * 6.2831853f});
        auto  base     = Quat::FromAxisAngle(FVec3::UnitX(), RadF {-std::numbers::pi_v<float> * .5f});
        auto  rotation = (yaw * base).Normalized();
        float radius = 3.4f * exp.scale, depth = 5 * exp.scale;
        FVec3 scale {radius * 2, radius * 2, depth};
        auto  world  = ComposeTransform(exp.origin, rotation, scale);
        auto  entity = engine->Entities()->Spawn(
            Components::NameComponent {.name = String64("HostArtilleryCrater")},
            Components::TransformComponent {.position = exp.origin, .rotation = rotation, .scale = scale},
            Components::WorldTransformComponent {.world = world, .previous = world},
            Components::DecalComponent {.albedoMap = policy.s_CraterTexID, .normalMap = policy.s_CraterNormalTexID, .roughness = .96f, .metallic = 0},
            CraterState {}
        );
        if (entity == Entity {})
            return std::unexpected(COM::Error::InvalidArgument);
        craters.push_back({entity, {.baseRadius = radius, .baseDepth = depth, .origin = exp.origin, .rotation = rotation}});
        exp.craterSpawned = true;
        return {};
    }

    void Release(Emitter& emitter) {
        engine->Entities()->Despawn(emitter.debris);
        engine->Entities()->Despawn(emitter.entity);
    }
};

System::System(): _impl(std::make_unique<Impl>()) {
}

System::~System() {
    if (_impl) {
        _impl->DetachHooks();
    }
    Clear();
}

System::System(System&&) noexcept = default;

auto System::operator=(System&& other) noexcept -> System& {
    if (this != &other) {
        if (_impl) {
            _impl->DetachHooks();
        }
        Clear();
        _impl = std::move(other._impl);
    }
    return *this;
}

auto System::Start(IEngine& engine) -> std::expected<void, COM::Error> {
    if (!_impl)
        _impl = std::make_unique<Impl>();
    if (_impl->engine.Get() != &engine) {
        _impl->DetachHooks();
        Clear();
        _impl->engine = COM::Ref<IEngine>(&engine);
        _impl->AttachHooks();
    }
    return _impl->Ensure();
}

auto System::Spawn(const SpawnInfo& info) -> std::expected<Entity, COM::Error> {
    if (!_impl || !_impl->engine || !std::isfinite(info.origin.x) || !std::isfinite(info.origin.y) || !std::isfinite(info.origin.z) ||
        !std::isfinite(info.scale) || info.scale <= 0 || info.scale > 100 || (info.kind != Kind::StandardFireball && info.kind != Kind::ArtilleryMortar))
        return std::unexpected(COM::Error::InvalidArgument);
    if (auto ready = _impl->Ensure(); !ready)
        return std::unexpected(ready.error());
    Component exp {.type = info.kind, .origin = info.origin, .scale = info.scale, .duration = info.kind == Kind::ArtilleryMortar ? 3.5f : 2.5f};
    if (info.kind == Kind::ArtilleryMortar)
        Policy::InitArtilleryParticles(exp, _impl->rng);
    else
        Policy::InitStandardFireballParticles(exp, _impl->rng);
    auto&  entities = *_impl->engine->Entities();
    FVec3  position = info.origin + FVec3 {0, 1.8f * info.scale, 0};
    auto   world    = CreateTranslation(position);
    Entity root     = entities.Spawn(
        Components::NameComponent {.name = String64("HostExplosion")}, Components::TransformComponent {.position = position},
        Components::WorldTransformComponent {.world = world, .previous = world},
        Components::LightComponent {
            .type = LightType::Point, .color = {1, .48f, .09f}, .intensity = 2800 * info.scale * info.scale, .radius = 1.5f, .range = 60 * info.scale
        },
        EmitterState {
            .fireParticles = uint32_t(exp.fireball.size()), .smokeParticles = uint32_t(exp.soilSmoke.size()), .shockwaves = uint32_t(exp.shockwaves.size())
        }
    );
    if (root == Entity {})
        return std::unexpected(COM::Error::InvalidArgument);
    Entity debris {};
    if (info.kind == Kind::ArtilleryMortar) {
        const auto  cache = QueryCache(*_impl->engine);
        MeshBuffers debrisBuffers {};
        AssetID     debrisKey {};
        if (cache) {
            const auto acquired = cache->AcquirePrimitive(kDebrisBoxRecipe);
            if (!acquired.HasValue()) {
                entities.Despawn(root);
                return std::unexpected(acquired.Error());
            }
            debrisBuffers = acquired.Value().buffers;
            debrisKey     = acquired.Value().key;
        } else {
            auto fb = _impl->EnsureFallbackDebrisMesh();
            if (!fb) {
                entities.Despawn(root);
                return std::unexpected(fb.error());
            }
            debrisBuffers = *fb;
        }

        float scale = info.scale;
        debris      = entities.Spawn(
            Components::NameComponent {.name = String64("HostArtilleryDebris")}, Components::TransformComponent {.position = info.origin},
            Components::HierarchyComponent {.parent = root},
            Components::MeshParticleEmitterComponent {
                .buffers       = debrisBuffers,
                .materialAsset = _impl->materialID,
                .maxParticles  = 48,
                .active        = true,
                .params        = {
                    .gravity     = {0, -18 * scale, 0},
                    .drag        = .32f,
                    .spawnOrigin = info.origin,
                    .initVelMin  = {-12 * scale, 6 * scale, -12 * scale},
                    .lifetimeMin = 2,
                    .initVelMax  = {12 * scale, 20 * scale, 12 * scale},
                    .lifetimeMax = 3,
                    .rotVelMin   = {-8, -8, -8},
                    .scaleMin    = .09f * scale,
                    .rotVelMax   = {8, 8, 8},
                    .scaleMax    = .27f * scale,
                    .startColor  = {.28f, .22f, .16f, 1},
                    .endColor    = {.28f, .22f, .16f, 1}
                }
            }
        );
        if (debris == Entity {}) {
            if (cache && debrisKey.IsValid()) {
                cache->ReleaseMesh(debrisKey);
            }
            entities.Despawn(root);
            return std::unexpected(COM::Error::InvalidArgument);
        }
        if (cache && debrisKey.IsValid()) {
            if (entities.Attach(debris, AssetResourceBindingComponent {.meshKey = debrisKey}) == nullptr) {
                cache->ReleaseMesh(debrisKey);
                entities.Despawn(debris);
                entities.Despawn(root);
                return std::unexpected(COM::Error::AllocationFailed);
            }
        }
    }
    _impl->emitters.push_back({root, debris, std::move(exp)});
    auto* audio = _impl->engine->Audio();
    audio->PostEvent(
        {.type       = AudioEventType::NoiseBurst3D,
         .position   = info.origin,
         .volume     = 1,
         .param1     = 60,
         .param2     = 3.5f,
         .duration   = .85f,
         .filterType = AudioFilterType::LowPass,
         .noiseType  = AudioNoiseType::Brownian}
    );
    audio->PostEvent(
        {.type     = AudioEventType::ToneSweep3D,
         .position = info.origin,
         .volume   = .85f,
         .param1   = 150,
         .param2   = 30,
         .duration = .45f,
         .waveType = AudioWaveformType::Sawtooth}
    );
    audio->PostEvent(
        {.type       = AudioEventType::NoiseBurst3D,
         .position   = info.origin,
         .volume     = .65f,
         .param1     = 320,
         .param2     = 1.4f,
         .duration   = .3f,
         .filterType = AudioFilterType::BandPass,
         .noiseType  = AudioNoiseType::Pink}
    );
    return root;
}

auto System::BeforeRender(IEngine& engine, float dt) -> std::expected<void, COM::Error> {
    if (!_impl || _impl->engine.Get() != &engine || !std::isfinite(dt) || dt < 0 || dt > 60)
        return std::unexpected(COM::Error::InvalidArgument);
    auto& entities = *engine.Entities();
    // IEntityLifecycle releases entries on ClearScene() and ProcessPending();
    // also honor deferred Despawn() calls made right before BeforeRender().
    std::erase_if(_impl->emitters, [&](Impl::Emitter& emitter) {
        if (entities.Get<Components::PendingDestroy>(emitter.entity) == nullptr)
            return false;
        _impl->Release(emitter);
        return true;
    });
    std::erase_if(_impl->craters, [&](const Impl::Crater& crater) {
        return entities.Get<Components::PendingDestroy>(crater.entity) != nullptr;
    });
    if (_impl->emitters.empty() && _impl->craters.empty())
        return {};
    if (auto ready = _impl->Ensure(); !ready)
        return ready;
    for (auto it = _impl->emitters.begin(); it != _impl->emitters.end();) {
        auto& exp = it->particles;
        exp.age += dt;
        if (exp.age > exp.duration) {
            _impl->Release(*it);
            it = _impl->emitters.erase(it);
            continue;
        }
        if (auto* light = entities.Get<Components::LightComponent>(it->entity)) {
            float flash      = std::exp(-exp.age * 5.5f);
            light->intensity = flash < .002f ? 0 : flash * (.92f + Hash31(exp.origin * exp.age) * .16f) * 2800 * exp.scale * exp.scale;
            light->color     = {1, .48f * flash + .1f, .09f * flash};
        }
        if (!exp.craterSpawned && exp.age >= .2f && exp.type == Kind::ArtilleryMortar)
            if (auto spawned = _impl->SpawnCrater(exp); !spawned)
                return spawned;
        Policy::UpdateGroup(exp.fireball, dt, false);
        Policy::UpdateGroup(exp.soilSmoke, dt, true);
        Sink sink {*engine.Debug()};
        _impl->policy.RenderBatchGPU(sink, exp);
        if (auto* state = entities.Get<EmitterState>(it->entity))
            state->age = exp.age;
        ++it;
    }
    for (auto it = _impl->craters.begin(); it != _impl->craters.end();) {
        auto& crater = it->info;
        crater.age += dt;
        if (crater.age >= crater.lifetime) {
            entities.Despawn(it->entity);
            it = _impl->craters.erase(it);
            continue;
        }
        if (auto* state = entities.Get<CraterState>(it->entity))
            state->age = crater.age;
        if (crater.age >= crater.lifetime - crater.fadeDuration) {
            float ease = std::pow(std::max(0.f, crater.lifetime - crater.age) / crater.fadeDuration, .75f);
            FVec3 scale {crater.baseRadius * 2 * ease, crater.baseRadius * 2 * ease, crater.baseDepth * ease};
            if (auto* transform = entities.Get<Components::TransformComponent>(it->entity))
                transform->scale = scale;
            if (auto* world = entities.Get<Components::WorldTransformComponent>(it->entity))
                world->world = ComposeTransform(crater.origin, crater.rotation, scale);
        }
        ++it;
    }
    return {};
}

void System::Remove(Entity entity) {
    if (!_impl || !_impl->engine)
        return;
    std::erase_if(_impl->emitters, [&](auto& emitter) {
        if (emitter.entity != entity)
            return false;
        _impl->Release(emitter);
        return true;
    });
    std::erase_if(_impl->craters, [&](auto& crater) {
        if (crater.entity != entity)
            return false;
        _impl->engine->Entities()->Despawn(entity);
        return true;
    });
}

void System::Clear() {
    if (!_impl || !_impl->engine)
        return;
    for (auto& emitter: _impl->emitters)
        _impl->Release(emitter);
    for (auto& crater: _impl->craters)
        _impl->engine->Entities()->Despawn(crater.entity);
    _impl->emitters.clear();
    _impl->craters.clear();
    _impl->engine->Entities()->Despawn(_impl->resources);
    _impl->resources = Entity {};
    if (_impl->materialID.IsValid()) {
        _impl->engine->Graphics()->UnregisterMaterial(_impl->materialID);
        _impl->materialID = MaterialID {};
    }
    _impl->DropSharedGPU();
}

void System::Stop(IEngine&) {
    if (_impl) {
        _impl->DetachHooks();
    }
    Clear();
    if (_impl)
        _impl->engine = {};
}

auto System::Size() const noexcept -> size_t {
    return _impl ? _impl->emitters.size() : 0;
}

auto System::CraterCount() const noexcept -> size_t {
    return _impl ? _impl->craters.size() : 0;
}
} // namespace ZHLN::Explosion
