// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <FallbackScene/FallbackScene.hpp>
#include <Toolkit/Graphics/ResourceScope.hpp>
#include <Terrain/Terrain.hpp>
#include <VFX/CombatFX.hpp>
#include <VFX/Explosion.hpp>
#include <VFX/Lightning.hpp>
#include <UI/HostUI.hpp>
#include <Zahlen/AppOutcome.hpp>
#include <Zahlen/Core/COM/Types.hpp>
#include <cmath>
#include <format>
#include <string>
#include <type_traits>
#include <string_view>
namespace ZHLN::Tools {
namespace TerrainDemoDetail {
// Terrain, VFX and the scene plugin each answer in the code the component that
// raises it owns. This is the last place those codes are still typed, so the code
// is carried as the cause -- three views into its own reflection table, no
// allocation, no rendering -- and `what` is the one thing only this composition
// knows: which step of the demo was running. Nothing is logged; the host prints the
// failure once, with both halves in it.
template <typename E>
    requires std::is_enum_v<E>
[[nodiscard]] auto Refuse(E cause, AppError answer, std::string_view what) -> AppFailure {
    return AppFailure {answer, ErrorSummary::Of(cause), std::string(what)};
}
} // namespace TerrainDemoDetail
// Real scene-host composition: noise/tint terrain, a heightfield collider,
// falling rigid bodies, decals, tracers, sparks, rings and procedural audio.
// No Engine facade, render graph registration, registry or engine service.
struct TerrainDiagnostic {
    Lightning::System lightning;
    Explosion::System explosions;
    Terrain::System       terrain;
    CombatFX::System    combat;
    ResourceScope       fallbackResources;
    bool                active     = false;
    bool                paused     = false;
    float               time       = 0;
    float               nextImpact = 0;
    float               dt         = 0;
    auto                Start(IEngine& engine, IAssetImporters& importers, bool buildBLAS)
        -> std::expected<void, AppFailure> {
        auto description                  = FallbackScene::DefaultPreset::FallbackScene();
        description.name                  = "Host terrain and combat";
        description.camera                = {.position = {0, 18, 32}, .pitch = -22};
        description.environment.enableRTR = buildBLAS;
        description.entities.clear();
        for (int i = 0; i < 8; ++i) {
            Scene::Entity stone;
            stone.name               = "TerrainDrop";
            stone.body               = Scene::BodyKind::Dynamic;
            stone.halfExtents        = {0.35f, 0.35f, 0.35f};
            stone.transform.position = {float(i * 2 - 7), float(10 + i), 0};
            stone.material.baseColor = {.35f, .3f, .25f, 1};
            description.entities.push_back(stone);
        }
        auto scene = Scene::Instantiate(engine, description, importers, {.buildBLAS = buildBLAS});
        if (!scene)
            return std::unexpected(TerrainDemoDetail::Refuse(scene.error(), AppError::SceneInitFailed, "scene instantiation"));
        fallbackResources = std::move(scene->fallbackResources);
        lightning.Start(engine);
        if (auto ready = explosions.Start(engine); !ready)
            return std::unexpected(TerrainDemoDetail::Refuse(ready.error(), AppError::SceneInitFailed, "explosion system start"));
        terrain.Start(engine);
        auto geometry = Terrain::Generate({.sampleCount = 64, .worldSize = 70, .maxHeight = 12, .type = Terrain::Type::Snow});
        if (!geometry)
            return std::unexpected(TerrainDemoDetail::Refuse(geometry.error(), AppError::SceneInitFailed, "terrain generation"));
        if (auto tile = terrain.Create(std::move(*geometry), {.position = {0, -5, 0}, .buildBLAS = buildBLAS}); !tile)
            return std::unexpected(TerrainDemoDetail::Refuse(tile.error(), AppError::SceneInitFailed, "terrain tile creation"));
        if (auto started = combat.Start(engine); !started)
            return std::unexpected(TerrainDemoDetail::Refuse(started.error(), AppError::SceneInitFailed, "combat system start"));
        active     = true;
        paused     = false;
        time       = 0;
        nextImpact = 0;
        return {};
    }
    auto Tick(IEngine& engine, float delta) -> std::expected<void, AppFailure> {
        dt = delta;
        if (!active || paused)
            return {};
        time += delta;
        nextImpact -= delta;
        if (nextImpact <= 0) {
            nextImpact    = .7f;
            const float x = std::sin(time * .65f) * 6, z = std::cos(time * .7f) * 4;
            const FVec3 point {x, terrain.SampleHeightAt(x, z) + .04f, z};
            if (auto impact = combat.SpawnImpact(engine, point, FVec3::UnitY(), 2); !impact)
                return std::unexpected(TerrainDemoDetail::Refuse(impact.error(), AppError::FrameTickFailed, "combat impact spawn"));
            if (lightning.Size() == 0) {
                auto bolt = lightning.Spawn(point + FVec3 {0, 35, 0}, point, {0, 18, 32});
                if (!bolt)
                    return std::unexpected(TerrainDemoDetail::Refuse(bolt.error(), AppError::FrameTickFailed, "lightning spawn"));
            }
            if (explosions.Size() < 2) {
                auto explosion = explosions.Spawn({.origin = point, .scale = .5f});
                if (!explosion)
                    return std::unexpected(TerrainDemoDetail::Refuse(explosion.error(), AppError::FrameTickFailed, "explosion spawn"));
            }
            combat.SpawnTracer({0, 12, 20}, point, 90, 2);
            combat.SpawnShockwaveRing(point, FVec3::UnitY(), 2, .5f);
        }
        return {};
    }
    auto BeforeRender(IEngine& engine, float delta) -> std::expected<void, AppFailure> {
        if (!active)
            return {};
        if (auto ready = terrain.BeforeRender(engine, delta); !ready)
            return std::unexpected(TerrainDemoDetail::Refuse(ready.error(), AppError::FrameTickFailed, "terrain pre-render"));
        if (auto ready = lightning.BeforeRender(engine, paused ? 0 : delta); !ready)
            return std::unexpected(TerrainDemoDetail::Refuse(ready.error(), AppError::FrameTickFailed, "lightning pre-render"));
        if (auto ready = explosions.BeforeRender(engine, paused ? 0 : delta); !ready)
            return std::unexpected(TerrainDemoDetail::Refuse(ready.error(), AppError::FrameTickFailed, "explosion pre-render"));
        if (auto ready = combat.BeforeRender(engine, paused ? 0 : delta); !ready)
            return std::unexpected(TerrainDemoDetail::Refuse(ready.error(), AppError::FrameTickFailed, "combat pre-render"));
        return {};
    }
    auto DrawUI(IEngine& engine, HostUI& hostUI) -> std::expected<void, AppFailure> {
        if (!active)
            return {};
        auto ui = hostUI.Context().BeginFrame(hostUI.ConsumeInput(dt));
        ui.BeginBox(
            "HostTerrainPanel",
            GUI::BoxConfig {.width = {.fixed = 300}, .color = {.05f, .07f, .1f, .9f}, .padding = 12, .gap = 8, .direction = GUI::Direction::Column}
        );
        ui.Text("COM TERRAIN + VFX", 18, {.35f, .88f, 1, 1});
        ui.Text("Snow terrain / heightfield / falling bodies\nHost lightning, explosions, debris and craters", 14, {.9f, .9f, .9f, 1});
        if (ui.Button(paused ? "Resume effects" : "Pause effects"))
            paused = !paused;
        if (ui.Button("Quit"))
            engine.RequestClose();
        ui.EndBox();
        hostUI.Submit(std::move(ui).End());
        return {};
    }
    void Stop(IEngine& engine) {
        combat.Stop(engine);
        explosions.Stop(engine);
        lightning.Stop(engine);
        terrain.Stop(engine);
        fallbackResources.Reset();
        active = false;
    }
};
} // namespace ZHLN::Tools
