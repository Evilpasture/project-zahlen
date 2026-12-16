// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <App/AppOutcome.hpp>
#include <FallbackScene/FallbackScene.hpp>
#include <Terrain/Terrain.hpp>
#include <UI/HostUI.hpp>
#include <VFX/CombatFX.hpp>
#include <VFX/Explosion.hpp>
#include <VFX/Lightning.hpp>
#include <Zahlen/COM/IDebugDraw.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/ISceneResourceCache.hpp>
#include <Zahlen/COM/IServiceRegistry.hpp>
#include <Zahlen/COM/ITextureCache.hpp>
#include <Zahlen/Engine/FrameTypes.hpp>
#include <Zahlen/Physics/PhysicsValues.hpp>
#include <cmath>
#include <expected>
#include <string>
#include <string_view>

namespace ZHLN::Tools {

// Real scene-host composition: snow terrain heightfield, falling rigid bodies,
// decals, tracers, lightning bolts, explosions, and 3D audio driven strictly
// through COM capabilities, ISceneResourceCache, and ITextureCache.
struct TerrainDiagnostic {
    Terrain::Geometry      geometry {};
    VFX::ExplosionTextures explosionTextures {};
    VFX::ImpactTextures    impactTextures {};
    bool                   active     = false;
    bool                   paused     = false;
    float                  time       = 0.0f;
    float                  nextImpact = 0.0f;
    float                  dt         = 0.0f;
    uint32_t               strikeSeed = 1;

    auto Start(IEngine& engine, IAssetImporters& importers, bool buildBLAS)
        -> std::expected<void, AppFailure> {
        auto* services = engine.Services();
        if (services == nullptr) {
            return std::unexpected(AppFailure {AppError::SceneInitFailed, ErrorSummary::Of(COM::Error::InvalidArgument), "missing service registry"});
        }
        auto cache    = services->Query<ISceneResourceCache>();
        auto textures = services->Query<ITextureCache>();
        if (!cache || !textures) {
            return std::unexpected(AppFailure {AppError::SceneInitFailed, ErrorSummary::Of(COM::Error::InvalidArgument), "missing asset cache services"});
        }

        auto description                  = FallbackScene::DefaultPreset::FallbackScene();
        description.name                  = "Host terrain and combat";
        description.camera                = {.position = {0.0f, 18.0f, 32.0f}, .pitch = -22.0f};
        description.environment.enableRTR = buildBLAS;
        description.entities.clear();
        for (int i = 0; i < 8; ++i) {
            Scene::Entity stone;
            stone.name               = "TerrainDrop";
            stone.body               = Scene::BodyKind::Dynamic;
            stone.halfExtents        = {0.35f, 0.35f, 0.35f};
            stone.transform.position = {static_cast<float>(i * 2 - 7), static_cast<float>(10 + i), 0.0f};
            stone.material.baseColor = {0.35f, 0.30f, 0.25f, 1.0f};
            description.entities.push_back(stone);
        }
        if (auto scene = Scene::Instantiate(engine, description, importers, {.buildBLAS = buildBLAS}); !scene) {
            return std::unexpected(AppFailure {AppError::SceneInitFailed, ErrorSummary::Of(scene.error()), "scene instantiation"});
        }

        auto expTex = VFX::AcquireExplosionTextures(*textures);
        if (!expTex.HasValue()) {
            return std::unexpected(AppFailure {AppError::SceneInitFailed, ErrorSummary::Of(expTex.Error()), "explosion texture setup"});
        }
        auto impTex = VFX::AcquireImpactTextures(*textures);
        if (!impTex.HasValue()) {
            VFX::ReleaseExplosionTextures(*textures, expTex.Value());
            return std::unexpected(AppFailure {AppError::SceneInitFailed, ErrorSummary::Of(impTex.Error()), "impact texture setup"});
        }
        explosionTextures = expTex.Value();
        impactTextures    = impTex.Value();

        auto generated = Terrain::Generate({.sampleCount = 64, .worldSize = 70.0f, .maxHeight = 12.0f, .type = Terrain::Type::Snow});
        if (!generated) {
            Stop(engine);
            return std::unexpected(AppFailure {AppError::SceneInitFailed, ErrorSummary::Of(generated.error()), "terrain generation"});
        }
        geometry = std::move(*generated);

        const Terrain::TileConfig tileConfig {
            .sampleCount    = geometry.sampleCount,
            .worldSize      = geometry.worldSize,
            .maxHeight      = 12.0f,
            .type           = Terrain::Type::Snow,
            .position       = {0.0, -5.0, 0.0},
            .buildBLAS      = buildBLAS,
            .createCollider = true,
        };
        if (auto tile = Terrain::SpawnTerrainTile(engine, *cache, geometry, tileConfig); !tile.HasValue()) {
            Stop(engine);
            return std::unexpected(AppFailure {AppError::SceneInitFailed, ErrorSummary::Of(tile.Error()), "terrain tile creation"});
        }

        active     = true;
        paused     = false;
        time       = 0.0f;
        nextImpact = 0.0f;
        strikeSeed = 1;
        return {};
    }

    auto Tick(IEngine& engine, float delta) -> std::expected<void, AppFailure> {
        dt = delta;
        if (!active || paused) return {};
        time += delta;
        nextImpact -= delta;
        if (nextImpact > 0.0f) return {};
        nextImpact = 0.7f;

        auto* services = engine.Services();
        auto* entities = engine.Entities();
        if (services == nullptr || entities == nullptr) return {};
        auto cache    = services->Query<ISceneResourceCache>();
        auto textures = services->Query<ITextureCache>();
        if (!cache || !textures) return {};

        const float x = std::sin(time * 0.65f) * 6.0f;
        const float z = std::cos(time * 0.70f) * 4.0f;
        const FVec3 point {x, Terrain::SampleHeight(geometry, x, z) - 5.0f + 0.04f, z};

        const Physics::RaycastResult hit {
            .normal   = FVec3::UnitY(),
            .position = point.Cast<double>(),
            .fraction = 1.0f,
            .hasHit   = true,
        };
        VFX::SpawnBulletImpact(engine, *textures, hit, VFX::SurfaceType::Dirt);

        if (auto* debug = engine.Debug()) {
            VFX::EmitTracer(*debug, FVec3 {0.0f, 12.0f, 20.0f}, point);
        }

        if (entities->EntitiesWith<VFX::LightningBoltComponent>().empty()) {
            const auto bolt = VFX::SpawnLightningBolt(
                engine,
                VFX::LightningBoltComponent {
                    .start       = point + FVec3 {0.0f, 35.0f, 0.0f},
                    .target      = point,
                    .seed        = strikeSeed++,
                    .branchCount = 3,
                }
            );
            if (!bolt.HasValue()) {
                return std::unexpected(AppFailure {AppError::FrameTickFailed, ErrorSummary::Of(bolt.Error()), "lightning spawn"});
            }
        }

        const auto explosion = VFX::SpawnExplosion(
            engine,
            *cache,
            VFX::ExplosionConfig {
                .origin   = point,
                .normal   = FVec3::UnitY(),
                .scale    = 0.5f,
                .seed     = strikeSeed,
                .textures = explosionTextures,
            }
        );
        if (!explosion.HasValue()) {
            return std::unexpected(AppFailure {AppError::FrameTickFailed, ErrorSummary::Of(explosion.Error()), "explosion spawn"});
        }
        return {};
    }

    auto BeforeRender(IEngine& engine, float delta) -> std::expected<void, AppFailure> {
        if (!active) return {};
        VFX::StepLightning(engine, FrameDt {paused ? 0.0f : delta});
        return {};
    }

    auto DrawUI(IEngine& engine, HostUI& hostUI) -> std::expected<void, AppFailure> {
        if (!active) return {};
        auto ui = hostUI.Context().BeginFrame(hostUI.ConsumeInput(dt));
        ui.BeginBox(
            "HostTerrainPanel",
            GUI::BoxConfig {.width = {.fixed = 300}, .color = {0.05f, 0.07f, 0.10f, 0.90f}, .padding = 12, .gap = 8, .direction = GUI::Direction::Column}
        );
        ui.Text("COM TERRAIN + VFX", 18, {0.35f, 0.88f, 1.0f, 1.0f});
        ui.Text("Snow terrain, heightfield, falling bodies\nLightning, explosions, debris, and decals", 14, {0.9f, 0.9f, 0.9f, 1.0f});
        if (ui.Button(paused ? "Resume effects" : "Pause effects")) {
            paused = !paused;
        }
        if (ui.Button("Quit")) {
            engine.RequestClose();
        }
        ui.EndBox();
        hostUI.Submit(std::move(ui).End());
        return {};
    }

    void Stop(IEngine& engine) noexcept {
        if (auto* services = engine.Services()) {
            if (auto textures = services->Query<ITextureCache>()) {
                VFX::ReleaseImpactTextures(*textures, impactTextures);
                VFX::ReleaseExplosionTextures(*textures, explosionTextures);
            }
        }
        impactTextures    = {};
        explosionTextures = {};
        geometry          = {};
        active            = false;
    }
};

} // namespace ZHLN::Tools
