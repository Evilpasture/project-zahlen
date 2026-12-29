// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

// Engine-tier contract tests for LifespanComponent, TickLifespans,
// PrimitiveResources::Spawn* helpers, IImmediateDraw::AddRibbon, and
// ISceneResourceCache / ITextureCache deduplication and teardown.

#include "TestsFramework.hpp"
#include "helpers/TestScene.hpp"

#include <Zahlen/COM/IImmediateDraw.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/COM/ISceneResourceCache.hpp>
#include <Zahlen/COM/IServiceRegistry.hpp>
#include <Zahlen/COM/ITextureCache.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/Render/PrimitiveResources.hpp>
#include <Zahlen/Render/Components.hpp>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>

namespace ZHLN::Test {
namespace {

[[nodiscard]] auto AliveAndActive(IEntities& entities, Entity entity) noexcept -> bool {
    return entity != Entity {} && entities.IsAlive(entity) &&
           entities.Get<Components::PendingDestroy>(entity) == nullptr;
}

} // namespace

void test_lifespan_fades_light_despawns_and_releases_cache_leases() {
    auto created = Scene::CreateHeadlessEngine("Resource lifecycle: lifespan");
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
    auto cache = services->Query<ISceneResourceCache>();
    if (!cache) {
        Expect(static_cast<bool>(cache));
        return;
    }

    const auto baseline = cache->Stats();

    // Cached primitive entity that expires via LifespanComponent.
    const Entity prop = PrimitiveResources::Spawn(
        engine, *cache, PrimitiveRecipe::Box(FVec3::Splat(0.5f)), Physics::Pose {}, MaterialConfig::Basic()
    );
    if (prop == Entity {}) {
        Expect(prop != Entity {});
        return;
    }
    Expect(entities->Attach(prop, Components::LifespanComponent {.remaining = 0.05f, .total = 0.05f, .fadeLight = false}) != nullptr);

    const auto whileAlive = cache->Stats();
    Expect(whileAlive.liveMeshEntries) == baseline.liveMeshEntries + 1u;
    Expect(whileAlive.liveMaterialEntries) == baseline.liveMaterialEntries + 1u;

    // Fading point light entity.
    const Components::TransformComponent tf {.position = {0.0f, 2.0f, 0.0f}};
    const auto                           mat   = tf.GetLocalMatrix();
    const Entity                         light = entities->Spawn(
        tf,
        Components::WorldTransformComponent {.world = mat, .previous = mat},
        Components::LightComponent {.type = LightType::Point, .color = {1.0f, 0.8f, 0.5f}, .intensity = 10.0f, .range = 12.0f},
        Components::LifespanComponent {.remaining = 0.20f, .total = 0.20f, .fadeLight = true}
    );
    Expect(light != Entity {});

    (void)engine.Tick(0.05f);
    Expect(!AliveAndActive(*entities, prop));
    Expect(AliveAndActive(*entities, light));
    if (const auto* lc = entities->Get<Components::LightComponent>(light)) {
        Expect(lc->intensity) == Approx(7.5f, 0.25f);
    }

    // One additional tick guarantees SceneCleanup retired the pending prop.
    (void)engine.Tick(0.05f);
    const auto afterProp = cache->Stats();
    Expect(afterProp.liveMeshEntries) == baseline.liveMeshEntries;
    Expect(afterProp.liveMaterialEntries) == baseline.liveMaterialEntries;

    // Advance past light expiry and confirm it is despawned.
    (void)engine.Tick(0.15f);
    Expect(!AliveAndActive(*entities, light));
}

void test_primitive_spawn_body_and_decal_helpers() {
    auto created = Scene::CreateHeadlessEngine("Resource lifecycle: spawn helpers");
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
    auto cache = services->Query<ISceneResourceCache>();
    if (!cache) {
        Expect(static_cast<bool>(cache));
        return;
    }

    const auto baseline = cache->Stats();

    // Dynamic box body attaches DynamicBodyComponent + MeshComponent + PBRComponent.
    const Entity dynBox = PrimitiveResources::Spawn(
        engine, *cache, PrimitiveRecipe::Box(FVec3::Splat(0.4f)),
        Physics::Pose {.position = {0.0, 4.0, 0.0}},
        MaterialConfig::Basic(),
        SpawnBody::Dynamic,
        Physics::DynamicMotion {.velocity = {1.0f, 2.0f, 0.0f}}
    );
    Expect(AliveAndActive(*entities, dynBox));
    Expect(entities->Get<Components::DynamicBodyComponent>(dynBox) != nullptr);
    Expect(entities->Get<Components::MeshComponent>(dynBox) != nullptr);
    Expect(entities->Get<Components::PBRComponent>(dynBox) != nullptr);

    // Unsupported dynamic shape (Plane) fails cleanly without leaving leaked entities or cache entries.
    const auto   beforeInvalid = cache->Stats();
    const Entity badPlane      = PrimitiveResources::Spawn(
        engine, *cache, PrimitiveRecipe::Plane(4.0f), Physics::Pose {}, MaterialConfig::Basic(), SpawnBody::Dynamic
    );
    Expect(badPlane == Entity {});
    (void)engine.Tick(0.01f);
    const auto afterInvalid = cache->Stats();
    Expect(afterInvalid.liveMeshEntries) == beforeInvalid.liveMeshEntries;
    Expect(afterInvalid.liveMaterialEntries) == beforeInvalid.liveMaterialEntries;

    // Static plane succeeds.
    const Entity staticPlane = PrimitiveResources::Spawn(
        engine, *cache, PrimitiveRecipe::Plane(4.0f), Physics::Pose {}, MaterialConfig::Basic(), SpawnBody::Static
    );
    Expect(AliveAndActive(*entities, staticPlane));
    Expect(entities->Get<Components::StaticBodyComponent>(staticPlane) != nullptr);

    // SpawnDecal validation: negative and NaN lifespans fail.
    const float nan = std::numeric_limits<float>::quiet_NaN();
    Expect(PrimitiveResources::SpawnDecal(engine, Components::DecalComponent {}, Physics::Pose {}, -1.0f) == Entity {});
    Expect(PrimitiveResources::SpawnDecal(engine, Components::DecalComponent {}, Physics::Pose {}, nan) == Entity {});

    // Persistent decal (lifespan == 0) has no LifespanComponent and survives ticks.
    const Entity persistent = PrimitiveResources::SpawnDecal(engine, Components::DecalComponent {}, Physics::Pose {}, 0.0f);
    Expect(AliveAndActive(*entities, persistent));
    Expect(entities->Get<Components::LifespanComponent>(persistent) == nullptr);

    // Timed decal auto-despawns after its lifespan elapses.
    const Entity timed = PrimitiveResources::SpawnDecal(engine, Components::DecalComponent {}, Physics::Pose {}, 0.03f);
    Expect(AliveAndActive(*entities, timed));
    Expect(entities->Get<Components::LifespanComponent>(timed) != nullptr);

    (void)engine.Tick(0.05f);
    Expect(!AliveAndActive(*entities, timed));
    Expect(AliveAndActive(*entities, persistent));

    entities->Despawn(dynBox);
    entities->Despawn(staticPlane);
    entities->Despawn(persistent);
    (void)engine.Tick(0.01f);
    const auto afterCleanup = cache->Stats();
    Expect(afterCleanup.liveMeshEntries) == baseline.liveMeshEntries;
    Expect(afterCleanup.liveMaterialEntries) == baseline.liveMaterialEntries;
}

void test_debug_draw_ribbon_and_caches() {
    auto created = Scene::CreateHeadlessEngine("Resource lifecycle: debug draw and caches");
    if (!created.has_value()) {
        Expect(created.has_value());
        return;
    }
    auto& engine   = **created;
    auto* debug    = engine.ImmediateDraw();
    auto* services = engine.Services();
    if (debug == nullptr || services == nullptr) {
        Expect(debug != nullptr);
        Expect(services != nullptr);
        return;
    }
    auto meshCache = services->Query<ISceneResourceCache>();
    auto texCache  = services->Query<ITextureCache>();
    if (!meshCache || !texCache) {
        Expect(static_cast<bool>(meshCache));
        Expect(static_cast<bool>(texCache));
        return;
    }

    // Degenerate ribbon inputs are safe no-ops; valid polyline survives to Tick and resets afterward.
    const std::array<FVec3, 4> pts {{{0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, {0.5f, 2.0f, 0.0f}, {0.0f, 3.0f, 0.0f}}};
    const FVec4                c0 {1.0f, 1.0f, 1.0f, 1.0f};
    const FVec4                c1 {0.2f, 0.6f, 1.0f, 0.0f};
    const float                nan = std::numeric_limits<float>::quiet_NaN();
    debug->AddRibbon(COM::Span<const FVec3> {}, c0, c1, 0.1f);
    debug->AddRibbon(COM::Span<const FVec3>(nullptr, 4), c0, c1, 0.1f);
    debug->AddRibbon(COM::Span<const FVec3>(pts.data(), 1), c0, c1, 0.1f);
    debug->AddRibbon(COM::Span<const FVec3>(pts.data(), pts.size()), c0, c1, 0.0f);
    debug->AddRibbon(COM::Span<const FVec3>(pts.data(), pts.size()), c0, c1, -0.2f);
    debug->AddRibbon(COM::Span<const FVec3>(pts.data(), pts.size()), c0, c1, nan);
    debug->AddRibbon(COM::Span<const FVec3>(pts.data(), pts.size()), c0, c1, 0.12f);
    debug->AddRibbon(COM::Span<const FVec3>(pts.data(), pts.size()), c0, 0.08f);
    (void)engine.Tick(1.0f / 60.0f);
    (void)engine.Tick(1.0f / 60.0f);

    // ISceneResourceCache rejects invalid (zero) CachedMeshID for AcquireStreams.
    const auto badStream = meshCache->AcquireStreams(CachedMeshID {}, MeshStreams {});
    Expect(!badStream.HasValue());

    // ITextureCache deduplicates by name + pixels and balances Acquire/Release to 0.
    constexpr Extent2D         extent {.width = 2, .height = 2};
    const std::array<uint8_t, 16> pixels {
        255, 0, 0, 255, 0, 255, 0, 255,
        0, 0, 255, 255, 255, 255, 255, 255,
    };
    constexpr std::string_view kName = "test/resource_lifecycle_dedup_tex";
    Expect(!texCache->Find(COM::StringView(kName)).HasValue());

    const auto first = texCache->AcquireTexture(COM::StringView(kName), extent, pixels, TextureFormat::RGBA8_SRGB, MipMode::Single);
    const auto second = texCache->AcquireTexture(COM::StringView(kName), extent, pixels, TextureFormat::RGBA8_SRGB, MipMode::Single);
    Expect(first.HasValue());
    Expect(second.HasValue());
    if (first.HasValue() && second.HasValue()) {
        Expect(first.Value() == second.Value());
        Expect(texCache->RefCountOf(first.Value())) == 2u;
        const auto found = texCache->Find(COM::StringView(kName));
        Expect(found.HasValue());
        if (found.HasValue()) Expect(found.Value() == first.Value());
        // Find must not increment refcount.
        Expect(texCache->RefCountOf(first.Value())) == 2u;
        texCache->ReleaseTexture(second.Value());
        Expect(texCache->RefCountOf(first.Value())) == 1u;
        texCache->ReleaseTexture(first.Value());
        Expect(texCache->RefCountOf(first.Value())) == 0u;
        Expect(!texCache->Find(COM::StringView(kName)).HasValue());
    }
}

void test_virtualized_handles_survive_device_recreation() {
    auto created = Scene::CreateHeadlessEngine("Resource lifecycle: device reset");
    if (!created.has_value()) {
        Expect(created.has_value());
        return;
    }
    auto& engine   = **created;
    auto* entities = engine.Entities();
    auto* graphics = engine.Graphics();
    auto* services = engine.Services();
    if (entities == nullptr || graphics == nullptr || services == nullptr) {
        Expect(entities != nullptr);
        Expect(graphics != nullptr);
        Expect(services != nullptr);
        return;
    }
    auto cache    = services->Query<ISceneResourceCache>();
    auto texCache = services->Query<ITextureCache>();
    if (!cache || !texCache) {
        Expect(static_cast<bool>(cache));
        Expect(static_cast<bool>(texCache));
        return;
    }

    const Entity cube = PrimitiveResources::Spawn(
        engine, *cache, PrimitiveRecipe::Box(FVec3::Splat(0.5f)), Physics::Pose {}, MaterialConfig::Basic()
    );
    Expect(AliveAndActive(*entities, cube));
    const auto* meshBefore = entities->Get<Components::MeshComponent>(cube);
    if (meshBefore == nullptr) {
        Expect(meshBefore != nullptr);
        return;
    }
    const BufferID   posBefore = meshBefore->buffers.positions;
    const MaterialID matBefore = meshBefore->materialAsset;

    constexpr Extent2D            extent {.width = 2, .height = 2};
    const std::array<uint8_t, 16> white {
        255, 255, 255, 255, 255, 255, 255, 255,
        255, 255, 255, 255, 255, 255, 255, 255,
    };
    const auto tex = texCache->AcquireTexture(COM::StringView("test/resource_lifecycle_reset_tex"), extent, white, TextureFormat::RGBA8_SRGB, MipMode::Single);
    Expect(tex.HasValue());

    const uint64_t genBefore = graphics->DeviceGeneration();
    const auto     recreated = graphics->RecreateGraphicsDevice();
    Expect(recreated.HasValue());
    Expect(graphics->DeviceGeneration()) > genBefore;

    // Virtual handles remain identical and usable without caller re-upload.
    const auto* meshAfter = entities->Get<Components::MeshComponent>(cube);
    Expect(meshAfter != nullptr);
    if (meshAfter != nullptr) {
        Expect(meshAfter->buffers.positions == posBefore);
        Expect(meshAfter->materialAsset == matBefore);
    }
    if (tex.HasValue()) {
        Expect(texCache->RefCountOf(tex.Value())) == 1u;
        const auto found = texCache->Find(COM::StringView("test/resource_lifecycle_reset_tex"));
        Expect(found.HasValue());
        if (found.HasValue()) Expect(found.Value() == tex.Value());
    }
    (void)engine.Tick(1.0f / 60.0f);

    if (tex.HasValue()) texCache->ReleaseTexture(tex.Value());
    entities->Despawn(cube);
    (void)engine.Tick(1.0f / 60.0f);
}

} // namespace ZHLN::Test
