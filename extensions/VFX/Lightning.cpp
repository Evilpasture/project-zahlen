// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Lightning.hpp"

#include <Zahlen/Render/MeshUpload.hpp>
#include <Zahlen/Render/ResourceScope.hpp>
#include <Zahlen/COM/IAssetFileProvider.hpp>
#include <Zahlen/COM/IAudioDevice.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/IEntityLifecycle.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/Core/COM/Ref.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <algorithm>
#include <cmath>
#include <string>

namespace ZHLN::Lightning {
namespace {
bool Finite(FVec3 p) {
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
}

[[nodiscard]] auto ContainsEntity(COM::Span<const Entity> span, Entity target) noexcept -> bool {
    for (size_t i = 0; i < span.size; ++i) {
        if (span.data[i] == target) {
            return true;
        }
    }
    return false;
}

constexpr AssetID kLightningClip = HashAssetID("vfx/lightning");

// Startup only, never a render tick: the host resolves the path here, in its own
// vocabulary, and the bytes cross the boundary once. HasClip() is asked on this
// device rather than cached in a static, so a second engine in the same process
// (tests, a second window) caches its own copy.
void EnsureLightningClip(IAssetFileProvider* files, IAudioDevice* audio) noexcept {
    if (audio == nullptr || files == nullptr || audio->HasClip(kLightningClip)) {
        return;
    }
    const auto opened = files->OpenVirtualFile(COM::StringView("resources/assets/audio/lightning.wav"));
    if (!opened) {
        return;
    }
    const auto bytes = (*opened)->Bytes();
    if (bytes.size == 0) {
        return;
    }
    audio->CacheClip(kLightningClip, bytes, AudioPlaybackMode::Decompressed);
}
} // namespace

struct System::Impl {
    struct Bolt {
        Entity          entity, flash, impact;
        ConfigInfo      config;
        GeneratedRibbon ribbon;
        MaterialID      materialID;
        MeshBuffers     mesh {};
        ResourceScope   resources {};
        bool            materialTracked = false;
        FVec3           ground;
        BoltState       state;
    };

    COM::Ref<IEngine> engine;
    std::vector<Bolt>      bolts;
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
            for (auto& bolt: self->bolts) {
                (void)self->Refresh(bolt);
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

    void OnCleanup(COM::Span<const Entity> pendingDestroy, bool clearAll) noexcept {
        if (clearAll) {
            // Each Bolt's ResourceScope releases its GPU mesh and material on
            // the current device generation without calling Despawn during ClearAll.
            bolts.clear();
            return;
        }
        std::erase_if(bolts, [&](const Bolt& bolt) { return ContainsEntity(pendingDestroy, bolt.entity); });
    }

    // Exposure is deliberately not a global write: independent hosts cannot
    // safely restore another host's settings. Flash uses owned light entities.
    auto Refresh(Bolt& bolt) -> std::expected<void, COM::Error> {
        auto& entities = *engine->Entities();
        auto& graphics = *engine->Graphics();
        if (!bolt.resources.MatchesDevice()) {
            bolt.resources.Reset(*engine->Graphics());
            bolt.mesh            = {};
            bolt.materialTracked = false;
        }
        if (!bolt.mesh.Valid()) {
            const auto& r        = bolt.ribbon;
            const auto  uploaded = MeshUpload::Upload(graphics, MeshUpload::Streams::Unindexed(r.positions, r.frames, r.surfaces));
            if (!uploaded.HasValue())
                return std::unexpected(uploaded.Error());
            bolt.mesh = uploaded.Value();
            (void)bolt.resources.Track(bolt.mesh);
        }
        // The ribbon grows while the bolt is drawn, so the *draw count* is what
        // changes. Keep bolt.mesh.vertexCount at the full uploaded capacity so
        // bolt.mesh.Valid() tracks GPU buffer ownership even while visibleVertices == 0.
        MeshBuffers drawBuffers = bolt.mesh;
        drawBuffers.vertexCount = bolt.state.visibleVertices;
        if (auto* shell = entities.Get<Components::MeshComponent>(bolt.entity))
            shell->buffers = drawBuffers;
        MaterialConfig cfg = graphics.GetMaterial(bolt.materialID).ValueOr(MaterialConfig {
            .alphaMode   = AlphaMode::Additive,
            .doubleSided = true,
        });
        float intensity = bolt.state.phase == Phase::SteppedLeader ? 15 : bolt.state.flashLuminance * bolt.config.emissiveIntensity;
        cfg.emissive    = {.88f * intensity, .95f * intensity, intensity};
        if (const auto reg = graphics.RegisterMaterial(bolt.materialID, cfg); !reg.HasValue())
            return std::unexpected(reg.Error());
        if (!bolt.materialTracked) {
            (void)bolt.resources.Track(bolt.materialID);
            bolt.materialTracked = true;
        }
        if (!entities.Attach(bolt.entity, bolt.state))
            return std::unexpected(COM::Error::InvalidArgument);
        if (auto* light = entities.Get<Components::LightComponent>(bolt.flash))
            light->intensity = bolt.state.flashLuminance * 8000000;
        if (auto* light = entities.Get<Components::LightComponent>(bolt.impact))
            light->intensity = bolt.state.flashLuminance * 4000000;
        return {};
    }

    void Release(Bolt& bolt) {
        auto& entities = *engine->Entities();
        bolt.resources.Reset();
        bolt.mesh            = {};
        bolt.materialTracked = false;
        entities.Despawn(bolt.flash);
        entities.Despawn(bolt.impact);
        entities.Despawn(bolt.entity);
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

void System::Start(IEngine& engine, IAssetFileProvider* files) {
    if (!_impl)
        _impl = std::make_unique<Impl>();
    if (_impl->engine.Get() == &engine)
        return;
    _impl->DetachHooks();
    Clear();
    _impl->engine = COM::Ref<IEngine>(&engine);
    _impl->AttachHooks();
    // First-use VFS reads belong here, not inside BeforeRender, and they go
    // through the host's provider: the engine has no file surface to offer.
    EnsureLightningClip(files, engine.Audio());
}

auto System::Spawn(FVec3 cloud, FVec3 ground, FVec3 camera, const ConfigInfo& cfg) -> std::expected<Entity, COM::Error> {
    if (!_impl || !_impl->engine || !Finite(cloud) || !Finite(ground) || !Finite(camera) || !std::isfinite(cfg.eta) || cfg.eta < 0 || cfg.eta > 8 ||
        !std::isfinite(cfg.peakCurrentKA) || cfg.peakCurrentKA < 0 || cfg.peakCurrentKA > 1000 || !std::isfinite(cfg.timeDilation) ||
        cfg.timeDilation < .001f || cfg.timeDilation > 1000 || !std::isfinite(cfg.ribbonWidth) || cfg.ribbonWidth <= 0 || cfg.ribbonWidth > 100 ||
        cfg.subdivisions < 0 || cfg.subdivisions > 8 || !std::isfinite(cfg.soundVolume) || cfg.soundVolume < 0 || cfg.soundVolume > 1000 ||
        !std::isfinite(cfg.emissiveIntensity) || cfg.emissiveIntensity < 0 || cfg.emissiveIntensity > 1e8f || (cloud - ground).LengthSquared() < 1e-4f ||
        !std::isfinite((cloud - ground).LengthSquared()))
        return std::unexpected(COM::Error::InvalidArgument);
    auto& entities = *_impl->engine->Entities();
    auto  ribbon   = GenerateRibbon(cloud, ground, camera, cfg, _impl->rng);
    if (ribbon.positions.empty())
        return std::unexpected(COM::Error::InvalidArgument);
    Entity entity = entities.Spawn(Components::NameComponent {.name = String64("HostLightning")}, Components::TransformComponent {});
    if (entity == Entity {})
        return std::unexpected(COM::Error::InvalidArgument);
    auto       identity = std::to_string(entity.index) + "_" + std::to_string(entity.generation);
    Impl::Bolt bolt {
        .entity     = entity,
        .flash      = Entity {},
        .impact     = Entity {},
        .config     = cfg,
        .ribbon     = std::move(ribbon),
        .materialID = HashMaterialID("host_lightning_mat_" + identity),
        .resources  = ResourceScope(*_impl->engine->Graphics()),
        .ground     = ground,
    };
    bolt.state.maxVertices = bolt.ribbon.maxVertices;
    const auto light       = [&](FVec3 position, float radius, float range) {
        return entities.Spawn(
            Components::TransformComponent {.position = position}, Components::HierarchyComponent {.parent = entity},
            Components::LightComponent {.type = LightType::Point, .color = {.88f, .95f, 1}, .intensity = 0, .radius = radius, .range = range}
        );
    };
    bolt.flash      = light(camera + FVec3 {0, 25, 0}, 12, 2000);
    bolt.impact     = light(ground + FVec3 {0, 20, 0}, 8, 500);
    const auto fail = [&](COM::Error error) -> std::expected<Entity, COM::Error> {
        _impl->Release(bolt);
        return std::unexpected(error);
    };
    if (bolt.flash == Entity {} || bolt.impact == Entity {})
        return fail(COM::Error::InvalidArgument);
    if (auto result = _impl->Refresh(bolt); !result)
        return fail(result.error());
    MeshBuffers drawBuffers = bolt.mesh;
    drawBuffers.vertexCount = bolt.state.visibleVertices;
    if (!entities.Attach(
            entity,
            Components::MeshComponent {.buffers = drawBuffers, .materialAsset = bolt.materialID, .cullRadius = 20000, .flags = DrawFlags::ExcludeFromTLAS}
        ))
        return fail(COM::Error::InvalidArgument);
    _impl->bolts.push_back(std::move(bolt));
    return entity;
}

auto System::BeforeRender(IEngine& engine, float dt) -> std::expected<void, COM::Error> {
    if (!_impl || _impl->engine.Get() != &engine || !std::isfinite(dt) || dt < 0 || dt > 60)
        return std::unexpected(COM::Error::InvalidArgument);
    auto& entities = *engine.Entities();
    // IEntityLifecycle owns teardown on ClearScene() and ProcessPending();
    // also honor deferred Despawn() calls made immediately before BeforeRender().
    for (auto it = _impl->bolts.begin(); it != _impl->bolts.end();) {
        if (entities.Get<Components::PendingDestroy>(it->entity) != nullptr) {
            _impl->Release(*it);
            it = _impl->bolts.erase(it);
            continue;
        }
        auto& bolt  = *it;
        auto& state = bolt.state;
        float delta = dt / bolt.config.timeDilation;
        state.phaseTime += delta;
        bool dead = false;
        switch (state.phase) {
            case Phase::SteppedLeader:
                state.visibleVertices =
                    uint32_t(std::min(double(state.maxVertices), double(state.visibleVertices) + double(state.maxVertices) * double(delta) / .04));
                // Triangles are the smallest visible unit.
                state.visibleVertices -= state.visibleVertices % 3;
                if (state.phaseTime >= .04f) {
                    state.visibleVertices = state.maxVertices;
                    state.phase           = Phase::ReturnStroke;
                    state.phaseTime       = 0;
                    // Best effort missing-content audio, matching the native demo. The
                    // clip was cached in Start(); naming it costs a refcount.
                    engine.Audio()->PostEvent(
                        {.type     = AudioEventType::OneShot3D,
                         .clip     = kLightningClip,
                         .position = bolt.ground,
                         .volume   = bolt.config.soundVolume}
                    );
                }
                break;
            case Phase::ReturnStroke: {
                float t = std::clamp(state.phaseTime / .15f, 0.f, 1.f) * 200;
                float x = t / 1.8f;
                x *= x;
                float ec             = std::exp(-(1.8f / 95) * std::sqrt(2 * 95 / 1.8f));
                state.currentKA      = (bolt.config.peakCurrentKA / ec) * (x / (1 + x)) * std::exp(-t / 95);
                state.flashLuminance = std::pow(std::max(state.currentKA, 0.f) / 30, 1.4f);
                if (state.phaseTime > .15f) {
                    state.phase     = Phase::Dissipating;
                    state.phaseTime = 0;
                }
                break;
            }
            case Phase::Dissipating:
                state.flashLuminance = std::exp(-state.phaseTime * 8) * .2f;
                dead                 = std::exp(-state.phaseTime * 8) < .01f;
                break;
        }
        if (dead) {
            _impl->Release(*it);
            it = _impl->bolts.erase(it);
            continue;
        }
        if (auto result = _impl->Refresh(bolt); !result)
            return result;
        ++it;
    }
    return {};
}

void System::Remove(Entity entity) {
    if (!_impl || !_impl->engine)
        return;
    std::erase_if(_impl->bolts, [&](auto& bolt) {
        if (bolt.entity != entity)
            return false;
        _impl->Release(bolt);
        return true;
    });
}

void System::Clear() {
    if (!_impl || !_impl->engine)
        return;
    for (auto& bolt: _impl->bolts)
        _impl->Release(bolt);
    _impl->bolts.clear();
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
    return _impl ? _impl->bolts.size() : 0;
}
} // namespace ZHLN::Lightning
