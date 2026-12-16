// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

// Contract tests for Phase 12 extensions/Terrain and extensions/VFX:
//   - TerrainGeometry validation, bilinear sampling, and content hashing.
//   - Terrain::SpawnTerrainTile deduplication, HeightField raycast, and teardown.
//   - VFX::SpawnLightningBolt + StepLightning ribbon submission and expiry.
//   - VFX::SpawnExplosion entity decomposition, refcount discipline, and auto-despawn.
//   - VFX::SpawnBulletImpact and EmitTracer behavior and refcount discipline.

#include "TestsFramework.hpp"
#include "helpers/TestScene.hpp"

#include <Terrain/Terrain.hpp>
#include <VFX/CombatFX.hpp>
#include <VFX/Explosion.hpp>
#include <VFX/Lightning.hpp>
#include <Zahlen/COM/IDebugDraw.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/ISceneResourceCache.hpp>
#include <Zahlen/COM/IServiceRegistry.hpp>
#include <Zahlen/COM/ISimulation.hpp>
#include <Zahlen/COM/ITextureCache.hpp>
#include <Zahlen/Core/COM/Contract.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/Render/RenderComponents.hpp>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace ZHLN::Test {
namespace {

[[nodiscard]] auto AliveAndActive(IEntities& entities, Entity entity) noexcept -> bool {
    return entity != Entity {} && entities.IsAlive(entity) &&
           entities.Get<Components::PendingDestroy>(entity) == nullptr;
}

class SpyDebugDraw final : public COM::Implements<SpyDebugDraw, IDebugDraw> {
  public:
    uint32_t lineCalls       = 0;
    uint32_t ribbonCalls     = 0;
    uint32_t totalRibbonPts  = 0;
    bool     allInputsFinite = true;
    bool     allWidthsValid  = true;

    void AddLine(const FVec3& start, const FVec3& end, const FVec4&, const FVec4&) noexcept override {
        ++lineCalls;
        if (!std::isfinite(start.x) || !std::isfinite(start.y) || !std::isfinite(start.z) ||
            !std::isfinite(end.x) || !std::isfinite(end.y) || !std::isfinite(end.z)) {
            allInputsFinite = false;
        }
    }

    void AddRibbon(COM::Span<const FVec3> points, const FVec4&, const FVec4&, float width) noexcept override {
        ++ribbonCalls;
        totalRibbonPts += static_cast<uint32_t>(points.size);
        if (!std::isfinite(width) || width <= 0.0f) allWidthsValid = false;
        for (size_t i = 0; i < points.size; ++i) {
            const FVec3 p = points.data[i];
            if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) {
                allInputsFinite = false;
            }
        }
    }

    void AddBillboards(TextureID, COM::Span<const BillboardQuad>, bool) noexcept override {}
    void AddDebugTriangles(COM::Span<const VertexPosition>, COM::Span<const VertexSurface>) noexcept override {}
    void SubmitParticles(const COM::ChainInNode*) noexcept override {}
    void SubmitMeshParticles(const COM::ChainInNode*) noexcept override {}
    void Clear() noexcept override {
        lineCalls      = 0;
        ribbonCalls    = 0;
        totalRibbonPts = 0;
    }
};

} // namespace

void test_terrain_geometry_validation_and_sampling() {
    // Reject invalid sample counts, world sizes, max heights, and non-finite inputs.
    Expect(!Terrain::Generate({.sampleCount = 0}).has_value());
    Expect(!Terrain::Generate({.sampleCount = 1}).has_value());
    Expect(!Terrain::Generate({.sampleCount = 2049}).has_value());
    Expect(!Terrain::Generate({.worldSize = 0.0f}).has_value());
    Expect(!Terrain::Generate({.worldSize = -10.0f}).has_value());
    Expect(!Terrain::Generate({.maxHeight = 0.0f}).has_value());

    const float              nan = std::numeric_limits<float>::quiet_NaN();
    const std::array<float, 3> tooShort {0.0f, 1.0f, 2.0f};
    const std::array<float, 4> withNan {0.0f, nan, 2.0f, 4.0f};
    Expect(!Terrain::FromHeights(2, 10.0f, tooShort).has_value());
    Expect(!Terrain::FromHeights(2, 10.0f, withNan).has_value());

    // Exact corners, bilinear center, and clamping on a 2x2 heightfield.
    const std::array<float, 4> heights {0.0f, 2.0f, 4.0f, 6.0f};
    const auto                 built = Terrain::FromHeights(2, 10.0f, heights);
    Expect(built.has_value());
    if (!built.has_value()) return;
    Expect(built->positions.size()) == 6u;
    Expect(built->frames.size()) == 6u;
    Expect(built->surfaces.size()) == 6u;
    Expect(Terrain::SampleHeight(*built, -5.0f, -5.0f)) == Approx(0.0f, 1e-4f);
    Expect(Terrain::SampleHeight(*built, 5.0f, -5.0f)) == Approx(2.0f, 1e-4f);
    Expect(Terrain::SampleHeight(*built, -5.0f, 5.0f)) == Approx(4.0f, 1e-4f);
    Expect(Terrain::SampleHeight(*built, 5.0f, 5.0f)) == Approx(6.0f, 1e-4f);
    Expect(Terrain::SampleHeight(*built, 0.0f, 0.0f)) == Approx(3.0f, 1e-4f);
    Expect(Terrain::SampleHeight(*built, -50.0f, -50.0f)) == Approx(0.0f, 1e-4f);
    Expect(Terrain::SampleHeight(*built, 50.0f, 50.0f)) == Approx(6.0f, 1e-4f);

    // ContentKey is deterministic, non-zero, and distinguishes buildBLAS and height changes.
    const CachedMeshID kBlas   = Terrain::ContentKey(*built, true);
    const CachedMeshID kNoBlas = Terrain::ContentKey(*built, false);
    Expect(kBlas.IsValid());
    Expect(kNoBlas.IsValid());
    Expect(kBlas != kNoBlas);

    // All three procedural terrain types generate finite, well-formed streams.
    for (Terrain::Type type: {Terrain::Type::Default, Terrain::Type::Snow, Terrain::Type::Desert}) {
        const auto gen = Terrain::Generate({.sampleCount = 8, .worldSize = 16.0f, .maxHeight = 5.0f, .type = type});
        Expect(gen.has_value());
        if (gen.has_value()) {
            Expect(gen->heights.size()) == 64u;
            Expect(gen->positions.size()) == 7u * 7u * 6u;
            Expect(Terrain::ContentKey(*gen, false).IsValid());
        }
    }
}

void test_terrain_spawn_dedup_raycast_and_teardown() {
    auto created = Scene::CreateHeadlessEngine("Phase12 terrain: spawn");
    if (!created.has_value()) {
        Expect(created.has_value());
        return;
    }
    auto& engine   = **created;
    auto* entities = engine.Entities();
    auto* sim      = engine.Simulation();
    auto* services = engine.Services();
    if (entities == nullptr || sim == nullptr || services == nullptr) {
        Expect(entities != nullptr);
        Expect(sim != nullptr);
        Expect(services != nullptr);
        return;
    }
    auto cache = services->Query<ISceneResourceCache>();
    if (!cache) {
        Expect(static_cast<bool>(cache));
        return;
    }

    const auto baseline = cache->Stats();

    // Invalid config is rejected without leaking cache entries.
    const float nan = std::numeric_limits<float>::quiet_NaN();
    Expect(!Terrain::SpawnTerrainTile(engine, *cache, Terrain::TileConfig {.position = {nan, 0.0, 0.0}}).HasValue());
    Expect(!Terrain::SpawnTerrainTile(engine, *cache, Terrain::TileConfig {.roughness = 1.5f}).HasValue());
    Expect(!Terrain::SpawnTerrainTile(engine, *cache, Terrain::TileConfig {.sampleCount = 1}).HasValue());

    const Terrain::TileConfig cfg {
        .sampleCount    = 16,
        .worldSize      = 20.0f,
        .maxHeight      = 4.0f,
        .type           = Terrain::Type::Snow,
        .position       = {0.0, -2.0, 0.0},
        .buildBLAS      = false,
        .createCollider = true,
    };
    const auto geometry = Terrain::Generate({.sampleCount = cfg.sampleCount, .worldSize = cfg.worldSize, .maxHeight = cfg.maxHeight, .type = cfg.type});
    Expect(geometry.has_value());
    if (!geometry.has_value()) return;

    const auto tileA = Terrain::SpawnTerrainTile(engine, *cache, *geometry, cfg);
    Terrain::TileConfig cfgB = cfg;
    cfgB.position            = {30.0, -2.0, 0.0};
    const auto tileB         = Terrain::SpawnTerrainTile(engine, *cache, *geometry, cfgB);
    Expect(tileA.HasValue());
    Expect(tileB.HasValue());
    if (!tileA.HasValue() || !tileB.HasValue()) return;

    Expect(entities->Get<Terrain::TileComponent>(tileA.Value()) != nullptr);
    Expect(entities->Get<Components::MeshComponent>(tileA.Value()) != nullptr);
    Expect(entities->Get<Components::StaticBodyComponent>(tileA.Value()) != nullptr);

    // Two identical tiles deduplicate to 1 cached mesh and 1 cached material.
    const auto statsLive = cache->Stats();
    Expect(statsLive.liveMeshEntries) == baseline.liveMeshEntries + 1u;
    Expect(statsLive.liveMaterialEntries) == baseline.liveMaterialEntries + 1u;
    Expect(statsLive.totalMeshUploads) == baseline.totalMeshUploads + 1u;

    (void)engine.Tick(1.0f / 60.0f);
    const Physics::RaycastResult hit = sim->Raycast(DVec3 {0.0, 20.0, 0.0}, FVec3 {0.0f, -1.0f, 0.0f}, 40.0f, Physics::BodyID {});
    Expect(hit.hasHit);
    if (hit.hasHit) {
        const double expectedY = static_cast<double>(Terrain::SampleHeight(*geometry, 0.0f, 0.0f)) - 2.0;
        Expect(hit.position.y) == Approx(expectedY, 0.15);
    }

    entities->Despawn(tileA.Value());
    entities->Despawn(tileB.Value());
    (void)engine.Tick(1.0f / 60.0f);
    const auto statsAfter = cache->Stats();
    Expect(statsAfter.liveMeshEntries) == baseline.liveMeshEntries;
    Expect(statsAfter.liveMaterialEntries) == baseline.liveMaterialEntries;
}

void test_lightning_spawn_ribbons_and_expiry() {
    auto created = Scene::CreateHeadlessEngine("Phase12 vfx: lightning");
    if (!created.has_value()) {
        Expect(created.has_value());
        return;
    }
    auto& engine   = **created;
    auto* entities = engine.Entities();
    if (entities == nullptr) {
        Expect(entities != nullptr);
        return;
    }

    // Invalid bolt parameters are rejected.
    Expect(!VFX::SpawnLightningBolt(engine, VFX::LightningBoltComponent {.start = {0, 0, 0}, .target = {0, 0, 0}}).HasValue());
    Expect(!VFX::SpawnLightningBolt(engine, VFX::LightningBoltComponent {.start = {0, 10, 0}, .target = {0, 0, 0}, .lifetime = 0.0f}).HasValue());

    const auto bolt = VFX::SpawnLightningBolt(
        engine,
        VFX::LightningBoltComponent {
            .start       = {0.0f, 24.0f, 0.0f},
            .target      = {0.0f, 0.0f, 0.0f},
            .intensity   = 18.0f,
            .lifetime    = 0.20f,
            .seed        = 42u,
            .branchCount = 3,
        }
    );
    Expect(bolt.HasValue());
    if (!bolt.HasValue()) return;
    Expect(entities->Get<VFX::LightningBoltComponent>(bolt.Value()) != nullptr);

    // Child flash light with HierarchyComponent and LifespanComponent (fadeLight = true).
    const auto lights = entities->EntitiesWith<Components::LightComponent>();
    Expect(lights.size()) == 1u;
    if (lights.size() == 1u) {
        const auto* hierarchy = entities->Get<Components::HierarchyComponent>(lights[0]);
        const auto* life      = entities->Get<Components::LifespanComponent>(lights[0]);
        Expect(hierarchy != nullptr);
        if (hierarchy != nullptr) Expect(hierarchy->parent == bolt.Value());
        Expect(life != nullptr);
        if (life != nullptr) Expect(life->fadeLight);
    }

    SpyDebugDraw spy;
    // Zero-dt step emits trunk + 3 branches without advancing age.
    VFX::StepLightning(*entities, spy, FrameDt {0.0f});
    Expect(spy.ribbonCalls) == 4u;
    Expect(spy.allInputsFinite);
    Expect(spy.allWidthsValid);
    if (const auto* comp = entities->Get<VFX::LightningBoltComponent>(bolt.Value())) {
        Expect(comp->age) == Approx(0.0f, 1e-6f);
    }

    // Mid-life step advances age and continues emitting ribbons.
    spy.Clear();
    VFX::StepLightning(*entities, spy, FrameDt {0.08f});
    Expect(spy.ribbonCalls) == 4u;
    if (const auto* comp = entities->Get<VFX::LightningBoltComponent>(bolt.Value())) {
        Expect(comp->age) == Approx(0.08f, 1e-5f);
    }

    // Also verify the IEngine convenience overload feeds the live engine without error.
    VFX::StepLightning(engine, FrameDt {0.02f});
    (void)engine.Tick(0.02f);

    // Stepping past lifetime despawns the bolt and emits no ribbon.
    spy.Clear();
    VFX::StepLightning(*entities, spy, FrameDt {0.15f});
    Expect(spy.ribbonCalls) == 0u;
    Expect(!AliveAndActive(*entities, bolt.Value()));
}

void test_explosion_decomposition_refcounts_and_auto_despawn() {
    auto created = Scene::CreateHeadlessEngine("Phase12 vfx: explosion");
    if (!created.has_value()) {
        Expect(created.has_value());
        return;
    }
    auto& engine   = **created;
    auto* entities = engine.Entities();
    auto* services = engine.Services();
    if (entities == nullptr || services == nullptr) {
        Expect(entities != nullptr);
        Expect(services != nullptr);
        return;
    }
    auto cache    = services->Query<ISceneResourceCache>();
    auto textures = services->Query<ITextureCache>();
    if (!cache || !textures) {
        Expect(static_cast<bool>(cache));
        Expect(static_cast<bool>(textures));
        return;
    }

    // Invalid configs fail cleanly.
    Expect(!VFX::SpawnExplosion(engine, *cache, VFX::ExplosionConfig {.scale = 0.0f}).HasValue());
    Expect(!VFX::SpawnExplosion(engine, *cache, VFX::ExplosionConfig {.smokeDuration = -1.0f}).HasValue());

    const auto shared = VFX::AcquireExplosionTextures(*textures);
    Expect(shared.HasValue());
    if (!shared.HasValue()) return;
    Expect(textures->RefCountOf(shared.Value().smoke)) == 1u;
    Expect(textures->RefCountOf(shared.Value().crater)) == 1u;

    const auto baseline = cache->Stats();
    const auto spawned  = VFX::SpawnExplosion(
        engine,
        *cache,
        VFX::ExplosionConfig {
            .origin              = {1.0f, 0.5f, -1.0f},
            .normal              = {0.0f, 1.0f, 0.0f},
            .scale               = 0.8f,
            .flashDuration       = 0.04f,
            .smokeDuration       = 0.08f,
            .debrisDuration      = 0.08f,
            .craterDuration      = 0.10f,
            .physicalDebrisCount = 4,
            .seed                = 7u,
            .spawnCrater         = true,
        }
    );
    Expect(spawned.HasValue());
    if (!spawned.HasValue()) {
        VFX::ReleaseExplosionTextures(*textures, shared.Value());
        return;
    }
    const auto& exp = spawned.Value();
    Expect(AliveAndActive(*entities, exp.flashLight));
    Expect(entities->Get<Components::LightComponent>(exp.flashLight) != nullptr);
    Expect(AliveAndActive(*entities, exp.smokeEmitter));
    Expect(entities->Get<Components::ParticleEmitterComponent>(exp.smokeEmitter) != nullptr);
    Expect(AliveAndActive(*entities, exp.debrisEmitter));
    Expect(entities->Get<Components::MeshParticleEmitterComponent>(exp.debrisEmitter) != nullptr);
    Expect(AliveAndActive(*entities, exp.crater));
    Expect(entities->Get<Components::DecalComponent>(exp.crater) != nullptr);
    Expect(exp.physicalDebrisCount) == 4u;
    for (uint32_t i = 0; i < exp.physicalDebrisCount; ++i) {
        Expect(AliveAndActive(*entities, exp.physicalDebris[i]));
        Expect(entities->Get<Components::DynamicBodyComponent>(exp.physicalDebris[i]) != nullptr);
        Expect(entities->Get<Components::LifespanComponent>(exp.physicalDebris[i]) != nullptr);
    }

    // Spawning must not increment shared texture refcounts.
    Expect(textures->RefCountOf(shared.Value().smoke)) == 1u;
    Expect(textures->RefCountOf(shared.Value().crater)) == 1u;

    // Advance past every component lifespan and verify full cleanup.
    (void)engine.Tick(0.06f);
    Expect(!AliveAndActive(*entities, exp.flashLight));
    (void)engine.Tick(0.06f);
    (void)engine.Tick(0.02f);
    Expect(!AliveAndActive(*entities, exp.smokeEmitter));
    Expect(!AliveAndActive(*entities, exp.debrisEmitter));
    Expect(!AliveAndActive(*entities, exp.crater));
    for (uint32_t i = 0; i < exp.physicalDebrisCount; ++i) {
        Expect(!AliveAndActive(*entities, exp.physicalDebris[i]));
    }
    const auto after = cache->Stats();
    Expect(after.liveMeshEntries) == baseline.liveMeshEntries;
    Expect(after.liveMaterialEntries) == baseline.liveMaterialEntries;

    VFX::ReleaseExplosionTextures(*textures, shared.Value());
    Expect(textures->RefCountOf(shared.Value().smoke)) == 0u;
    Expect(textures->RefCountOf(shared.Value().crater)) == 0u;
}

void test_combat_fx_bullet_impact_and_tracer() {
    auto created = Scene::CreateHeadlessEngine("Phase12 vfx: combat fx");
    if (!created.has_value()) {
        Expect(created.has_value());
        return;
    }
    auto& engine   = **created;
    auto* entities = engine.Entities();
    auto* services = engine.Services();
    if (entities == nullptr || services == nullptr) {
        Expect(entities != nullptr);
        Expect(services != nullptr);
        return;
    }
    auto textures = services->Query<ITextureCache>();
    if (!textures) {
        Expect(static_cast<bool>(textures));
        return;
    }

    const auto shared = VFX::AcquireImpactTextures(*textures);
    Expect(shared.HasValue());
    if (!shared.HasValue()) return;
    Expect(textures->RefCountOf(shared.Value().albedo)) == 1u;

    // Miss hit produces no decal.
    VFX::SpawnBulletImpact(engine, *textures, Physics::RaycastResult {.hasHit = false}, VFX::SurfaceType::Concrete);
    Expect(entities->EntitiesWith<Components::DecalComponent>().empty());

    // Valid hit spawns one auto-despawning decal and preserves texture refcount.
    const Physics::RaycastResult hit {
        .normal   = {0.0f, 1.0f, 0.0f},
        .position = {2.0, 0.0, -3.0},
        .fraction = 0.5f,
        .hasHit   = true,
    };
    VFX::SpawnBulletImpact(engine, *textures, hit, VFX::SurfaceType::Metal);
    const auto decals = entities->EntitiesWith<Components::DecalComponent>();
    Expect(decals.size()) == 1u;
    if (decals.size() == 1u) {
        Expect(entities->Get<Components::LifespanComponent>(decals[0]) != nullptr);
        if (const auto* decal = entities->Get<Components::DecalComponent>(decals[0])) {
            Expect(decal->albedoMap == shared.Value().albedo);
        }
    }
    Expect(textures->RefCountOf(shared.Value().albedo)) == 1u;

    // EmitTracer forwards valid segments and skips non-finite endpoints.
    SpyDebugDraw spy;
    const float  nan = std::numeric_limits<float>::quiet_NaN();
    VFX::EmitTracer(spy, {0.0f, 1.0f, 0.0f}, {0.0f, 1.0f, 10.0f});
    VFX::EmitTracer(spy, {nan, 1.0f, 0.0f}, {0.0f, 1.0f, 10.0f});
    Expect(spy.lineCalls) == 1u;
    Expect(spy.allInputsFinite);

    VFX::ReleaseImpactTextures(*textures, shared.Value());
    Expect(textures->RefCountOf(shared.Value().albedo)) == 0u;
}

} // namespace ZHLN::Test
