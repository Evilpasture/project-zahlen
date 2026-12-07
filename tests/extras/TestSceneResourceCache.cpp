// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "TestsFramework.hpp"
#include "helpers/TestScene.hpp"

#include <Assets/AssetLibrary.hpp>
#include <Assets/EnvironmentSync.hpp>
#include <Assets/SceneResourceCache.hpp>
#include <Toolkit/Geometry/GeometryPrimitives.hpp>
#include <Toolkit/Graphics/MeshUpload.hpp>
#include <Toolkit/Graphics/ResourceScope.hpp>
#include <Toolkit/SceneSpawn/SceneSpawn.hpp>
#include <Terrain/Terrain.hpp>
#include <VFX/Explosion.hpp>
#include <VFX/Lightning.hpp>
#include <Zahlen/Asset/AssetID.hpp>
#include <Zahlen/COM/EngineFactory.hpp>
#include <Zahlen/COM/IAssetLibrary.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/COM/ISceneResourceCache.hpp>
#include <Zahlen/COM/IServiceRegistry.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/Render/EnvironmentImage.hpp>

#include <array>
#include <cmath>
#include <cstdint>
#include <span>
#include <vector>

namespace {

using namespace ZHLN;
using Test::ExpectEq;
using Test::ExpectFalse;
using Test::ExpectTrue;

[[nodiscard]] auto SameBuffers(const MeshBuffers& a, const MeshBuffers& b) noexcept -> bool {
    return a.positions == b.positions &&
           a.tangentFrames == b.tangentFrames &&
           a.surfaces == b.surfaces &&
           a.indices == b.indices &&
           a.vertexCount == b.vertexCount &&
           a.indexCount == b.indexCount;
}

struct SceneResourceCacheSuite {
    struct Tests {
        std::expected<void, Test::TestFailure> raw_engine_has_no_builtin_resource_cache_and_spawner_dedups_fallback() {
            auto created = CreateEngine(
                COM::InChain(
                    AppConfig {.appName = String64("RawCacheCheck")},
                    WindowConfig {.width = 64, .height = 64, .vsync = false, .headless = true},
                    RenderConfig {.validationMode = ValidationMode::Off}
                )
            );
            if (!ExpectTrue(created.has_value())) {
                return {};
            }
            auto engine = std::move(*created);
            ExpectTrue(!engine->Services()->Query<ISceneResourceCache>());

            // Unbound SceneSpawner fails cleanly without leaking.
            SceneSpawner unbound {};
            ExpectFalse(unbound.Usable());
            ExpectFalse(unbound.Visual(PrimitiveRecipe::Box({0.5f, 0.5f, 0.5f})).IsValid());

            // Without ISceneResourceCache registered, SceneSpawner deduplicates
            // primitives and inline materials inside its own generation-aware
            // fallback ResourceScope, and frees everything on Reset().
            SceneSpawner spawner(*engine);
            ExpectTrue(spawner.Usable());
            ExpectFalse(spawner.HasCache());
            const Entity first = spawner.Visual(PrimitiveRecipe::Box({0.5f, 0.5f, 0.5f}));
            ExpectTrue(first.IsValid());
            PrimitiveRecipe sameBox = PrimitiveRecipe::Box({0.5f, 0.5f, 0.5f});
            sameBox.radius          = 99.0f; // unused for Box
            sameBox.height          = -0.0f;
            MaterialConfig sameMat  = MaterialConfig::Basic();
            sameMat.emissive        = {-0.0f, 0.0f, 0.0f};
            const Entity second     = spawner.Visual(sameBox, {.pose = {.position = {2.0, 0.0, 0.0}}}, sameMat);
            ExpectTrue(second.IsValid());
            ExpectEq(spawner.FallbackResources().MeshCount(), size_t {1});
            ExpectEq(spawner.FallbackResources().MaterialCount(), size_t {1});

            const auto* meshA = engine->Entities()->Get<Components::MeshComponent>(first);
            const auto* meshB = engine->Entities()->Get<Components::MeshComponent>(second);
            ExpectTrue(meshA != nullptr && meshA->buffers.Valid());
            ExpectTrue(meshB != nullptr && SameBuffers(meshA->buffers, meshB->buffers));
            const MaterialID matId = meshA != nullptr ? meshA->materialAsset : MaterialID {};
            ExpectEq(meshB != nullptr ? meshB->materialAsset.raw : 0ull, matId.raw);

            // Different texture slots must NOT collide in fallback MaterialKey.
            MaterialConfig textured = MaterialConfig::Basic();
            textured.albedoMap      = TextureID {42};
            const Entity third      = spawner.Visual(PrimitiveRecipe::Box({0.5f, 0.5f, 0.5f}), {}, textured);
            ExpectTrue(third.IsValid());
            ExpectEq(spawner.FallbackResources().MeshCount(), size_t {1});
            ExpectEq(spawner.FallbackResources().MaterialCount(), size_t {2});

            // Two independent SceneSpawner instances isolate fallback materials via
            // per-instance salting: resetting spawner A keeps spawner B's live.
            SceneSpawner other(*engine);
            const Entity otherEnt = other.Visual(PrimitiveRecipe::Box({0.5f, 0.5f, 0.5f}));
            ExpectTrue(otherEnt.IsValid());
            const MaterialID otherMat = engine->Entities()->Get<Components::MeshComponent>(otherEnt)->materialAsset;
            ExpectTrue(otherMat.IsValid() && otherMat.raw != matId.raw);

            spawner.Reset();
            ExpectEq(spawner.FallbackResources().MeshCount(), size_t {0});
            ExpectFalse(engine->Graphics()->GetMaterial(matId).HasValue());
            ExpectTrue(engine->Graphics()->GetMaterial(otherMat).HasValue());

            // Automatic DeviceGeneration() reset across RecreateGraphicsDevice().
            const uint64_t genBefore = other.FallbackResources().DeviceGeneration();
            ExpectTrue(engine->RecreateGraphicsDevice().HasValue());
            ExpectFalse(other.FallbackResources().MatchesDevice());
            const Entity afterReset = other.Visual(PrimitiveRecipe::Box({0.5f, 0.5f, 0.5f}));
            ExpectTrue(afterReset.IsValid());
            ExpectTrue(other.FallbackResources().MatchesDevice());
            ExpectTrue(other.FallbackResources().DeviceGeneration() != genBefore);
            ExpectEq(other.FallbackResources().MeshCount(), size_t {1});
            ExpectEq(other.FallbackResources().MaterialCount(), size_t {1});
            other.Reset();
            return {};
        }

        std::expected<void, Test::TestFailure> hundred_boxes_share_one_gpu_upload_and_one_inline_material() {
            auto created = Test::Scene::CreateHeadlessEngine("CacheDedup100", 128, 128);
            if (!ExpectTrue(created.has_value())) {
                return {};
            }
            auto engine = std::move(*created);
            auto cache  = engine->Services()->Query<ISceneResourceCache>();
            if (!ExpectTrue(static_cast<bool>(cache))) {
                return {};
            }

            SceneSpawner spawner(*engine);
            const auto   matCfg = MaterialConfig::Basic({0.4f, 0.6f, 0.8f, 1.0f}, 0.35f, 0.1f);

            std::vector<Entity> boxes;
            boxes.reserve(100);
            MeshBuffers firstBuffers {};
            MaterialID  firstMaterial {};
            for (uint32_t i = 0; i < 100; ++i) {
                // Vary unused fields (`radius`, `height`) and -0.0f vs +0.0f to verify
                // canonical recipe deduplication.
                PrimitiveRecipe recipe = PrimitiveRecipe::Box({0.5f, 0.5f, 0.5f});
                recipe.radius          = static_cast<float>(i) * 3.0f;
                recipe.height          = static_cast<float>(i) * 7.0f;
                MaterialConfig cfg     = matCfg;
                cfg.emissive           = {(i & 1u) ? -0.0f : 0.0f, 0.0f, 0.0f};

                const Entity e = spawner.Visual(
                    recipe, {.pose = {.position = {static_cast<double>(i), 0.0, 0.0}}}, cfg
                );
                if (!ExpectTrue(e.IsValid())) {
                    return {};
                }
                const auto* mc = engine->Entities()->Get<Components::MeshComponent>(e);
                if (!ExpectTrue(mc != nullptr && mc->buffers.Valid())) {
                    return {};
                }
                if (i == 0) {
                    firstBuffers  = mc->buffers;
                    firstMaterial = mc->materialAsset;
                } else {
                    ExpectTrue(SameBuffers(mc->buffers, firstBuffers));
                    ExpectEq(mc->materialAsset.raw, firstMaterial.raw);
                }
                boxes.push_back(e);
            }

            const auto stats = cache->Stats();
            ExpectEq(stats.liveMeshEntries, uint32_t {1});
            ExpectEq(stats.totalMeshUploads, uint64_t {1});
            ExpectEq(stats.totalMeshRefs, uint64_t {100});
            ExpectEq(stats.liveMaterialEntries, uint32_t {1});
            ExpectEq(stats.totalMaterialCreates, uint64_t {1});
            ExpectEq(stats.totalMaterialRefs, uint64_t {100});

            // Despawning 99 leaves the single upload & material alive with refcount 1.
            for (size_t i = 0; i < 99; ++i) {
                engine->Entities()->Despawn(boxes[i]);
            }
            ExpectTrue(engine->Tick(0.016f).HasValue());
            const auto after99 = cache->Stats();
            ExpectEq(after99.liveMeshEntries, uint32_t {1});
            ExpectEq(after99.totalMeshRefs, uint64_t {1});
            ExpectEq(after99.liveMaterialEntries, uint32_t {1});
            ExpectEq(after99.totalMaterialRefs, uint64_t {1});
            ExpectTrue(engine->Graphics()->GetMaterial(firstMaterial).HasValue());

            // Despawning the last box frees both the GPU mesh and the inline material.
            engine->Entities()->Despawn(boxes[99]);
            ExpectTrue(engine->Tick(0.016f).HasValue());
            const auto after100 = cache->Stats();
            ExpectEq(after100.liveMeshEntries, uint32_t {0});
            ExpectEq(after100.totalMeshRefs, uint64_t {0});
            ExpectEq(after100.liveMaterialEntries, uint32_t {0});
            ExpectEq(after100.totalMaterialRefs, uint64_t {0});
            ExpectFalse(engine->Graphics()->GetMaterial(firstMaterial).HasValue());
            const VertexPosition dummy {};
            ExpectFalse(engine->Graphics()->UpdateBuffer(firstBuffers.positions, std::span(&dummy, 1)).HasValue());
            return {};
        }

        std::expected<void, Test::TestFailure> streams_validation_meshlets_and_rebind_entity_mesh() {
            auto created = Test::Scene::CreateHeadlessEngine("CacheStreamsAndRebind", 128, 128);
            if (!ExpectTrue(created.has_value())) {
                return {};
            }
            auto engine = std::move(*created);
            auto cache  = engine->Services()->Query<ISceneResourceCache>();
            if (!ExpectTrue(static_cast<bool>(cache))) {
                return {};
            }

            const auto tetra = GeometryPrimitives::MakeTetrahedron();
            const SceneCache::MeshStreams desc {
                .positions     = COM::Span<const VertexPosition>(tetra.positions.data(), tetra.positions.size()),
                .tangentFrames = COM::Span<const VertexTangentFrame>(tetra.tangentFrames.data(), tetra.tangentFrames.size()),
                .surfaces      = COM::Span<const VertexSurface>(tetra.surfaces.data(), tetra.surfaces.size()),
                .indices       = COM::Span<const std::byte>(
                    reinterpret_cast<const std::byte*>(tetra.indices.data()), tetra.indices.size() * sizeof(uint32_t)
                ),
                .indexSize     = tetra.indices.empty() ? uint8_t {0} : uint8_t {4},
                .buildBLAS     = false,
                .buildMeshlets = true,
            };

            // Zero/invalid content key is strictly rejected (no pointer-address keying).
            const auto badZero = cache->AcquireStreams(AssetID {}, desc, false);
            ExpectFalse(badZero.HasValue());
            ExpectEq(badZero.Error(), COM::Error::InvalidArgument);

            // Invalid primitive recipes are rejected.
            ExpectFalse(cache->AcquirePrimitive(PrimitiveRecipe::Box({0.0f, 1.0f, 1.0f})).HasValue());
            ExpectFalse(cache->AcquirePrimitive(PrimitiveRecipe::Sphere(std::numeric_limits<float>::quiet_NaN())).HasValue());

            const AssetID keyStream = HashAssetID("test/custom_tetra_meshlet");
            const auto    first     = cache->AcquireStreams(keyStream, desc, /*retainCpuForRecovery=*/true);
            if (!ExpectTrue(first.HasValue())) {
                return {};
            }
            ExpectTrue(first.Value().buffers.Valid());
            ExpectTrue(first.Value().buffers.meshletCount > 0);

            // Second acquire with same content key reuses existing upload.
            const auto second = cache->AcquireStreams(keyStream, desc, false);
            ExpectTrue(second.HasValue());
            ExpectTrue(SameBuffers(first.Value().buffers, second.Value().buffers));
            ExpectEq(cache->Stats().liveMeshEntries, uint32_t {1});
            ExpectEq(cache->Stats().totalMeshRefs, uint64_t {2});

            // RebindEntityMesh switches an entity from box -> stream mesh and releases box.
            SceneSpawner spawner(*engine);
            const Entity e = spawner.Visual(PrimitiveRecipe::Box({1.0f, 1.0f, 1.0f}));
            if (!ExpectTrue(e.IsValid())) {
                return {};
            }
            const AssetID oldBoxKey = engine->Entities()->Get<AssetResourceBindingComponent>(e)->meshKey;
            ExpectEq(cache->Stats().liveMeshEntries, uint32_t {2});

            ExpectTrue(cache->RebindEntityMesh(e, keyStream).HasValue());
            ExpectFalse(cache->LookupMesh(oldBoxKey).HasValue());
            ExpectTrue(SameBuffers(engine->Entities()->Get<Components::MeshComponent>(e)->buffers, first.Value().buffers));
            ExpectEq(cache->Stats().liveMeshEntries, uint32_t {1});
            ExpectEq(cache->Stats().totalMeshRefs, uint64_t {3});

            ExpectTrue(cache->ReleaseMesh(keyStream));
            ExpectTrue(cache->ReleaseMesh(keyStream));
            engine->Entities()->Despawn(e);
            ExpectTrue(engine->Tick(0.016f).HasValue());
            ExpectEq(cache->Stats().liveMeshEntries, uint32_t {0});
            ExpectEq(cache->Stats().liveMaterialEntries, uint32_t {0});
            return {};
        }

        std::expected<void, Test::TestFailure> three_level_lod_despawn_releases_all_three_meshes() {
            auto created = Test::Scene::CreateHeadlessEngine("CacheLOD3", 128, 128);
            if (!ExpectTrue(created.has_value())) {
                return {};
            }
            auto engine = std::move(*created);
            auto cache  = engine->Services()->Query<ISceneResourceCache>();
            if (!ExpectTrue(static_cast<bool>(cache))) {
                return {};
            }

            const auto lod0 = cache->AcquirePrimitive(PrimitiveRecipe::Sphere(1.0f));
            const auto lod1 = cache->AcquirePrimitive(PrimitiveRecipe::Box({0.8f, 0.8f, 0.8f}));
            const auto lod2 = cache->AcquirePrimitive(PrimitiveRecipe::Tetrahedron());
            const auto mat  = cache->AcquireMaterial(MaterialConfig::Basic({0.7f, 0.5f, 0.3f, 1.0f}));
            if (!ExpectTrue(lod0.HasValue() && lod1.HasValue() && lod2.HasValue() && mat.HasValue())) {
                return {};
            }

            Components::LODComponent lodComp {};
            lodComp.count              = 3;
            lodComp.currentLOD         = 1;
            lodComp.levels[0].distance = 10.0f;
            lodComp.levels[1].distance = 30.0f;
            lodComp.levels[2].distance = 80.0f;

            const Entity e = engine->Entities()->Spawn(
                Components::NameComponent {.name = String64("LODTree")},
                Components::TransformComponent {},
                Components::WorldTransformComponent {},
                Components::MeshComponent {.materialAsset = mat.Value(), .cullRadius = 2.0f},
                lodComp
            );
            if (!ExpectTrue(e.IsValid())) {
                return {};
            }

            const std::array<AssetID, 3> keys {lod0.Value().key, lod1.Value().key, lod2.Value().key};
            ExpectTrue(cache->BindEntityLODs(e, COM::Span<const AssetID>(keys.data(), keys.size())).HasValue());
            engine->Entities()->Get<AssetResourceBindingComponent>(e)->materialKey = mat.Value();

            // Drop caller's temporary acquire refs so only the entity holds the 3 LODs.
            ExpectTrue(cache->ReleaseMesh(keys[0]));
            ExpectTrue(cache->ReleaseMesh(keys[1]));
            ExpectTrue(cache->ReleaseMesh(keys[2]));

            const auto* meshComp = engine->Entities()->Get<Components::MeshComponent>(e);
            const auto* liveLod  = engine->Entities()->Get<Components::LODComponent>(e);
            ExpectTrue(meshComp != nullptr && liveLod != nullptr);
            ExpectTrue(SameBuffers(meshComp->buffers, lod1.Value().buffers));
            ExpectTrue(SameBuffers(liveLod->levels[0].buffers, lod0.Value().buffers));
            ExpectTrue(SameBuffers(liveLod->levels[1].buffers, lod1.Value().buffers));
            ExpectTrue(SameBuffers(liveLod->levels[2].buffers, lod2.Value().buffers));
            ExpectEq(cache->Stats().liveMeshEntries, uint32_t {3});
            ExpectEq(cache->Stats().totalMeshRefs, uint64_t {3});

            const BufferID pos0 = lod0.Value().buffers.positions;
            const BufferID pos1 = lod1.Value().buffers.positions;
            const BufferID pos2 = lod2.Value().buffers.positions;

            engine->Entities()->Despawn(e);
            ExpectTrue(engine->Tick(0.016f).HasValue());

            ExpectEq(cache->Stats().liveMeshEntries, uint32_t {0});
            ExpectEq(cache->Stats().totalMeshRefs, uint64_t {0});
            ExpectEq(cache->Stats().liveMaterialEntries, uint32_t {0});
            ExpectFalse(cache->LookupMesh(keys[0]).HasValue());
            ExpectFalse(cache->LookupMesh(keys[1]).HasValue());
            ExpectFalse(cache->LookupMesh(keys[2]).HasValue());

            const VertexPosition dummy {};
            const auto           bytes = std::as_bytes(std::span(&dummy, 1));
            ExpectFalse(engine->Graphics()->UpdateBuffer(pos0, bytes).HasValue());
            ExpectFalse(engine->Graphics()->UpdateBuffer(pos1, bytes).HasValue());
            ExpectFalse(engine->Graphics()->UpdateBuffer(pos2, bytes).HasValue());
            return {};
        }

        std::expected<void, Test::TestFailure> clear_scene_empty_span_drains_all_meshes_and_materials_immediately() {
            auto created = Test::Scene::CreateHeadlessEngine("CacheClearAll", 128, 128);
            if (!ExpectTrue(created.has_value())) {
                return {};
            }
            auto engine = std::move(*created);
            auto cache  = engine->Services()->Query<ISceneResourceCache>();
            if (!ExpectTrue(static_cast<bool>(cache))) {
                return {};
            }

            SceneSpawner spawner(*engine);
            for (int i = 0; i < 8; ++i) {
                ExpectTrue(spawner.Visual(
                    PrimitiveRecipe::Box({0.5f, 0.5f, 0.5f}), {},
                    MaterialConfig::Basic({0.1f * static_cast<float>(i + 1), 0.2f, 0.3f, 1.0f})
                ).IsValid());
            }
            ExpectTrue(spawner.Visual(PrimitiveRecipe::Sphere(1.2f)).IsValid());
            ExpectTrue(spawner.Visual(PrimitiveRecipe::Cone(0.5f, 1.5f)).IsValid());

            const auto lodA = cache->AcquirePrimitive(PrimitiveRecipe::Cylinder(0.4f, 1.0f));
            const auto lodB = cache->AcquirePrimitive(PrimitiveRecipe::Plane(5.0f));
            if (!ExpectTrue(lodA.HasValue() && lodB.HasValue())) {
                return {};
            }
            const Entity lodEntity = engine->Entities()->Spawn(Components::LODComponent {.count = 2});
            const std::array<AssetID, 2> lodKeys {lodA.Value().key, lodB.Value().key};
            ExpectTrue(cache->BindEntityLODs(lodEntity, COM::Span<const AssetID>(lodKeys.data(), lodKeys.size())).HasValue());
            ExpectTrue(cache->ReleaseMesh(lodKeys[0]));
            ExpectTrue(cache->ReleaseMesh(lodKeys[1]));

            ExpectTrue(cache->Stats().liveMeshEntries == 5);
            ExpectTrue(cache->Stats().liveMaterialEntries == 9);

            // ClearScene() invokes IEntityLifecycle with clearAll == true and an empty span.
            engine->ClearScene();

            const auto drained = cache->Stats();
            ExpectEq(drained.liveMeshEntries, uint32_t {0});
            ExpectEq(drained.totalMeshRefs, uint64_t {0});
            ExpectEq(drained.liveMaterialEntries, uint32_t {0});
            ExpectEq(drained.totalMaterialRefs, uint64_t {0});
            return {};
        }

        std::expected<void, Test::TestFailure> device_recreate_recovers_primitives_lod_terrain_vfx_prefab_and_ibl() {
            auto created = Test::Scene::CreateHeadlessEngine("CacheDeviceLostAll", 160, 120);
            if (!ExpectTrue(created.has_value())) {
                return {};
            }
            auto engine = std::move(*created);
            auto cache  = engine->Services()->Query<ISceneResourceCache>();
            auto assets = engine->Services()->Query<IAssetLibrary>();
            if (!ExpectTrue(static_cast<bool>(cache) && static_cast<bool>(assets))) {
                return {};
            }

            // 1. Primitive with extended material descriptor chain (MaterialConfig + Material::Clearcoat).
            const auto ccMat = cache->AcquireMaterial(
                MaterialConfig::Basic({0.85f, 0.25f, 0.20f, 1.0f}, 0.25f, 0.5f),
                Material::Clearcoat {.clearcoatFactor = 0.75f, .clearcoatRoughnessFactor = 0.12f}
            );
            if (!ExpectTrue(ccMat.HasValue())) {
                return {};
            }
            SceneSpawner spawner(*engine);
            const Entity unitBox = spawner.Visual(PrimitiveRecipe::Box({0.5f, 0.5f, 0.5f}), {}, ccMat.Value());
            if (!ExpectTrue(unitBox.IsValid())) {
                return {};
            }
            engine->Entities()->Get<AssetResourceBindingComponent>(unitBox)->materialKey = ccMat.Value();

            // 2. Retained & transient AcquireStreams meshes.
            const auto tetra = GeometryPrimitives::MakeTetrahedron();
            const SceneCache::MeshStreams streamDesc {
                .positions     = COM::Span<const VertexPosition>(tetra.positions.data(), tetra.positions.size()),
                .tangentFrames = COM::Span<const VertexTangentFrame>(tetra.tangentFrames.data(), tetra.tangentFrames.size()),
                .surfaces      = COM::Span<const VertexSurface>(tetra.surfaces.data(), tetra.surfaces.size()),
                .indexSize     = 0,
                .buildBLAS     = false,
            };
            const auto retainedInfo  = cache->AcquireStreams(HashAssetID("recover/retained"), streamDesc, true);
            const auto transientInfo = cache->AcquireStreams(HashAssetID("recover/transient"), streamDesc, false);
            if (!ExpectTrue(retainedInfo.HasValue() && transientInfo.HasValue())) {
                return {};
            }
            const Entity retainedEnt = engine->Entities()->Spawn(
                Components::MeshComponent {.buffers = retainedInfo.Value().buffers, .materialAsset = ccMat.Value()},
                AssetResourceBindingComponent {.meshKey = retainedInfo.Value().key}
            );
            const Entity transientEnt = engine->Entities()->Spawn(
                Components::MeshComponent {.buffers = transientInfo.Value().buffers, .materialAsset = ccMat.Value()},
                AssetResourceBindingComponent {.meshKey = transientInfo.Value().key}
            );

            // 3. 3-level LOD entity with active currentLOD == 1 (must stay synced on MeshComponent!).
            const auto l0 = cache->AcquirePrimitive(PrimitiveRecipe::Sphere(1.0f));
            const auto l1 = cache->AcquirePrimitive(PrimitiveRecipe::Cylinder(0.6f, 2.0f));
            const auto l2 = cache->AcquirePrimitive(PrimitiveRecipe::Cone(0.6f, 2.0f));
            if (!ExpectTrue(l0.HasValue() && l1.HasValue() && l2.HasValue())) {
                return {};
            }
            Components::LODComponent lodComp {};
            lodComp.count              = 3;
            lodComp.currentLOD         = 1;
            lodComp.levels[0].distance = 10.0f;
            lodComp.levels[1].distance = 25.0f;
            lodComp.levels[2].distance = 60.0f;
            const Entity lodEnt = engine->Entities()->Spawn(
                Components::TransformComponent {.position = {0.0f, 0.0f, -15.0f}},
                Components::WorldTransformComponent {},
                Components::MeshComponent {.materialAsset = ccMat.Value(), .cullRadius = 2.0f},
                lodComp
            );
            const std::array<AssetID, 3> lodKeys {l0.Value().key, l1.Value().key, l2.Value().key};
            ExpectTrue(cache->BindEntityLODs(lodEnt, COM::Span<const AssetID>(lodKeys.data(), lodKeys.size())).HasValue());
            ExpectTrue(cache->ReleaseMesh(lodKeys[0]));
            ExpectTrue(cache->ReleaseMesh(lodKeys[1]));
            ExpectTrue(cache->ReleaseMesh(lodKeys[2]));

            // 4. Terrain tile.
            Terrain::System terrain;
            terrain.Start(*engine);
            auto terrainGeom = Terrain::Generate({.sampleCount = 8, .worldSize = 16.0f, .maxHeight = 2.0f});
            if (!ExpectTrue(terrainGeom.has_value())) {
                return {};
            }
            Terrain::CreateInfo terrainInfo {};
            terrainInfo.createPhysics = false;
            terrainInfo.buildBLAS     = false;
            const auto terrainEnt = terrain.Create(std::move(*terrainGeom), terrainInfo);
            if (!ExpectTrue(terrainEnt.has_value())) {
                return {};
            }

            // 5. Lightning bolt.
            Lightning::System lightning;
            lightning.Start(*engine, nullptr);
            const auto boltEnt = lightning.Spawn({0.0f, 25.0f, 0.0f}, {0.0f, 0.0f, 0.0f}, {0.0f, 5.0f, 20.0f}, {});
            if (!ExpectTrue(boltEnt.has_value())) {
                return {};
            }

            // 6. Explosion artillery mortar — its unit-box debris shares `unitBox`'s cache entry!
            const uint32_t meshEntriesBeforeExplosion = cache->Stats().liveMeshEntries;
            Explosion::System explosion;
            if (!ExpectTrue(explosion.Start(*engine).has_value())) {
                return {};
            }
            Explosion::SpawnInfo expInfo {};
            expInfo.kind   = Explosion::Kind::ArtilleryMortar;
            expInfo.origin = {2.0f, 0.0f, 0.0f};
            expInfo.scale  = 1.0f;
            const auto expEnt = explosion.Spawn(expInfo);
            if (!ExpectTrue(expEnt.has_value())) {
                return {};
            }
            ExpectEq(cache->Stats().liveMeshEntries, meshEntriesBeforeExplosion); // Shared unit box!
            const auto debrisEmitters = engine->Entities()->EntitiesWith<Components::MeshParticleEmitterComponent>();
            if (!ExpectEq(debrisEmitters.size(), size_t {1})) {
                return {};
            }
            const Entity debrisEnt = debrisEmitters[0];

            // 7. Prefab registered in IAssetLibrary.
            const auto uploadPrefabMesh = [&]() -> std::pair<MeshBuffers, MaterialID> {
                const auto box = GeometryPrimitives::MakeBox({0.25f, 0.25f, 0.25f});
                const auto buf = MeshUpload::Upload(
                    *engine->Graphics(),
                    MeshUpload::Streams::From(box.positions, box.indices, box.tangentFrames, box.surfaces)
                );
                const auto mat = engine->Graphics()->CreateMaterial(MaterialConfig::Basic({0.2f, 0.8f, 0.3f, 1.0f}));
                return {buf.ValueOr(MeshBuffers {}), mat.HasValue() ? mat.Value() : MaterialID {}};
            };
            const auto [prefabBuf1, prefabMat1] = uploadPrefabMesh();
            const AssetID prefabPartMesh = HashAssetID("recover/box_part");
            const PrefabPartInfo part1 {.meshAsset = prefabPartMesh, .materialAsset = prefabMat1, .mesh = prefabBuf1};
            const auto prefabHash = assets->RegisterPrefab(COM::InChain(PrefabRegistrationInfo {
                .virtualPath = "recover/box.glb",
                .parts       = COM::Span<const PrefabPartInfo>(&part1, 1),
            }));
            if (!ExpectTrue(prefabHash.HasValue())) {
                return {};
            }
            const auto prefabInst = assets->Instantiate(prefabHash.Value());
            Entity     prefabMeshEnt {};
            for (const Entity candidate : prefabInst) {
                if (engine->Entities()->Get<Components::MeshComponent>(candidate) != nullptr) {
                    prefabMeshEnt = candidate;
                    break;
                }
            }
            if (!ExpectTrue(prefabMeshEnt.IsValid())) {
                return {};
            }

            // 8. HDR IBL environment image.
            const std::vector<float> hdrPixels(4u * 2u * 4u, 0.5f);
            const auto envCached = assets->CacheEnvironmentImage(COM::InChain(EnvironmentImageCacheInfo {
                .key    = "recover/sky.hdr",
                .extent = {.width = 4, .height = 2},
                .rgba   = COM::Span<const float>(hdrPixels.data(), hdrPixels.size()),
            }));
            ExpectTrue(envCached);
            (void)engine->Entities()->Spawn(Components::EnvironmentMapComponent {.source = String256("recover/sky.hdr")});
            ExpectTrue(Assets::SyncEnvironment(*engine).HasValue());

            const uint64_t genBefore = engine->DeviceGeneration();
            ExpectTrue(engine->RecreateGraphicsDevice().HasValue());
            ExpectTrue(engine->DeviceGeneration() > genBefore);

            // Replace prefab GPU buffers for the new generation and sync HDR IBL + extensions, then tick 1 frame.
            const auto [prefabBuf2, prefabMat2] = uploadPrefabMesh();
            const PrefabPartGPUInfo part2 {.meshAsset = prefabPartMesh, .mesh = prefabBuf2, .material = prefabMat2};
            ExpectTrue(assets->ReplacePrefabGPUResources(COM::InChain(PrefabGPUReplacementInfo {
                .hash             = prefabHash.Value(),
                .deviceGeneration = engine->DeviceGeneration(),
                .expectedRevision = 1,
                .parts            = COM::Span<const PrefabPartGPUInfo>(&part2, 1),
            })).HasValue());
            ExpectTrue(Assets::SyncEnvironment(*engine).HasValue());
            ExpectTrue(terrain.BeforeRender(*engine, 0.016f).has_value());
            ExpectTrue(lightning.BeforeRender(*engine, 0.016f).has_value());
            ExpectTrue(explosion.BeforeRender(*engine, 0.016f).has_value());
            ExpectTrue(engine->Tick(0.016f).HasValue());

            ExpectTrue(cache->Stats().deviceRecoveries >= 1);

            // Primitive + extended inline material recovered with identical MaterialID.
            const auto* boxMeshAfter = engine->Entities()->Get<Components::MeshComponent>(unitBox);
            ExpectTrue(boxMeshAfter != nullptr && boxMeshAfter->buffers.Valid());
            ExpectEq(boxMeshAfter->materialAsset.raw, ccMat.Value().raw);
            ExpectTrue(engine->Graphics()->GetMaterial(ccMat.Value()).HasValue());
            if (const auto inspected = engine->Graphics()->InspectMaterial(ccMat.Value()); ExpectTrue(inspected.has_value())) {
                ExpectTrue(std::abs((*inspected)->Clearcoat().clearcoatFactor - 0.75f) < 1e-4f);
            }

            // Retained stream recovered; transient stream cleared (no stale handle).
            ExpectTrue(engine->Entities()->Get<Components::MeshComponent>(retainedEnt)->buffers.Valid());
            ExpectFalse(engine->Entities()->Get<Components::MeshComponent>(transientEnt)->buffers.Valid());

            // 3-level LOD recovered AND active currentLOD (1) re-synced onto MeshComponent.
            const auto* lodAfter     = engine->Entities()->Get<Components::LODComponent>(lodEnt);
            const auto* lodMeshAfter = engine->Entities()->Get<Components::MeshComponent>(lodEnt);
            ExpectTrue(lodAfter != nullptr && lodMeshAfter != nullptr);
            ExpectTrue(lodAfter->levels[0].buffers.Valid());
            ExpectTrue(lodAfter->levels[1].buffers.Valid());
            ExpectTrue(lodAfter->levels[2].buffers.Valid());
            ExpectTrue(SameBuffers(lodMeshAfter->buffers, lodAfter->levels[lodAfter->currentLOD].buffers));

            // Terrain, lightning, explosion debris, and prefab all valid.
            ExpectTrue(engine->Entities()->Get<Components::MeshComponent>(*terrainEnt)->buffers.Valid());
            const auto* boltMeshAfter = engine->Entities()->Get<Components::MeshComponent>(*boltEnt);
            ExpectTrue(boltMeshAfter != nullptr && boltMeshAfter->buffers.positions.IsValid());
            const auto* debrisAfter = engine->Entities()->Get<Components::MeshParticleEmitterComponent>(debrisEnt);
            ExpectTrue(debrisAfter != nullptr && debrisAfter->buffers.Valid());
            ExpectTrue(SameBuffers(debrisAfter->buffers, boxMeshAfter->buffers)); // Still sharing unit box!
            ExpectTrue(engine->Graphics()->GetMaterial(debrisAfter->materialAsset).HasValue());
            const auto* prefabMeshAfter = engine->Entities()->Get<Components::MeshComponent>(prefabMeshEnt);
            ExpectTrue(prefabMeshAfter != nullptr && SameBuffers(prefabMeshAfter->buffers, prefabBuf2));
            ExpectEq(prefabMeshAfter->materialAsset.raw, prefabMat2.raw);

            // ClearScene() drains Terrain, Lightning, Explosion, and ISceneResourceCache via IEntityLifecycle.
            engine->ClearScene();
            ExpectEq(terrain.Size(), size_t {0});
            ExpectEq(lightning.Size(), size_t {0});
            ExpectEq(explosion.Size(), size_t {0});
            ExpectEq(cache->Stats().liveMeshEntries, uint32_t {0});
            ExpectEq(cache->Stats().liveMaterialEntries, uint32_t {0});
            return {};
        }

        std::expected<void, Test::TestFailure> spawner_inferred_shapes_and_mesh_upload_errors() {
            static_assert(std::is_same_v<MeshUpload::Streams, ZHLN::MeshStreams>);
            static_assert(std::is_same_v<SceneCache::MeshStreams, ZHLN::MeshStreams>);

            auto created = CreateEngine(COM::InChain(WindowConfig {.headless = true}));
            if (!ExpectTrue(created.has_value())) {
                return {};
            }
            auto engine = std::move(*created);
            auto& gfx   = *engine->Graphics();

            // MeshUpload::Upload surfaces COM::Error::InvalidArgument on bad streams.
            const auto emptyRes = MeshUpload::Upload(gfx, MeshUpload::Streams {});
            ExpectFalse(emptyRes.HasValue());
            ExpectEq(emptyRes.Error(), COM::Error::InvalidArgument);

            const auto box = GeometryPrimitives::MakeBox({0.5f, 0.5f, 0.5f});
            MeshUpload::Streams badIndex = MeshUpload::Streams::Unindexed(box.positions);
            badIndex.indexSize           = 3;
            const auto badIdxRes         = MeshUpload::Upload(gfx, badIndex);
            ExpectFalse(badIdxRes.HasValue());
            ExpectEq(badIdxRes.Error(), COM::Error::InvalidArgument);

            // Inferred physics shapes on SceneSpawner (plus explicit-shape override).
            SceneSpawner spawner(*engine);
            ExpectTrue(spawner.Static(PrimitiveRecipe::Plane(10.0f)).IsValid());
            ExpectFalse(spawner.Dynamic(PrimitiveRecipe::Plane(10.0f)).IsValid());
            ExpectTrue(spawner.Dynamic(PrimitiveRecipe::Box({0.5f, 0.5f, 0.5f})).IsValid());
            ExpectTrue(spawner.Static(PrimitiveRecipe::Sphere(0.75f)).IsValid());
            ExpectTrue(spawner.Kinematic(PrimitiveRecipe::Cylinder(0.4f, 1.2f)).IsValid());
            ExpectTrue(spawner.Static(PrimitiveRecipe::Cone(0.6f, 1.4f)).IsValid());
            ExpectTrue(spawner.Visual(PrimitiveRecipe::Tetrahedron()).IsValid());
            ExpectFalse(spawner.Static(PrimitiveRecipe::Tetrahedron()).IsValid());
            ExpectTrue(spawner.Static(PrimitiveRecipe::Tetrahedron(), Physics::Sphere {0.6f}).IsValid());
            // Plain Entity return without [[nodiscard]] allows discarding.
            spawner.Visual(PrimitiveRecipe::Box({0.25f, 0.25f, 0.25f}));
            return {};
        }
    };
};

} // namespace
