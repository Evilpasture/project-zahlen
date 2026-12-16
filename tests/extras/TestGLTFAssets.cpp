// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#include "helpers/GLTFFixture.hpp"
#include "helpers/TestScene.hpp"
#include <Animation/Components.hpp>
#include <TestsFramework.hpp>
#include <Assets/AssetLibrary.hpp>
#include <Zahlen/COM/IAssetLibrary.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/COM/IServiceRegistry.hpp>
#include <Zahlen/Render/MeshUpload.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <FileSystem/VFS.hpp>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <glTF/GLTFAssets.hpp>
namespace {
auto Fixture(std::string_view path) {
    const auto text = ZHLN::Test::GLTFFixture;
    return ZHLN::GLTF::Decode({reinterpret_cast<const uint8_t*>(text.data()), text.size()}, path);
}
enum class RecoveryExercise { StateOnly, InitialFrame, RecoveredFrame };
auto ExerciseGPURecovery(RecoveryExercise mode) -> std::expected<void, ZHLN::Test::TestFailure> {
    using namespace ZHLN;
    using Test::ExpectEq;
    using Test::ExpectTrue;
    auto created = Test::Scene::CreateHeadlessEngine("COM glTF recovery");
    if (!ExpectTrue(created.has_value()))
        return {};
    auto  engine = std::move(*created);
    auto assetsRef = engine->Services()->Query<IAssetLibrary>(); auto& assets = *assetsRef;
    auto& gfx    = *engine->Graphics();
    auto& ecs    = *engine->Entities();
    auto  doc    = Fixture("recover.gltf");
    if (!ExpectTrue(doc.has_value()))
        return {};
    doc->parts.push_back(doc->parts[0]); // two instances of one uploaded primitive
    auto asset = GLTF::Upload(assets, gfx, engine->Simulation(), *doc, {.buildBLAS = false});
    if (!ExpectTrue(asset.has_value()))
        return {};
    auto hit = GLTF::Upload(assets, gfx, engine->Simulation(), *doc, {.buildBLAS = false});
    if (ExpectTrue(hit.has_value()))
        ExpectTrue(!GLTF::RebuildGPUResources(*engine.Get(), *doc, *hit, {.buildBLAS = false}).has_value());
    ExpectTrue(gfx.AllocateJoints(7).HasValue()); // force a nonzero live palette offset
    const auto entities = Test::Scene::SpawnPrefab(assets, asset->hash, PrefabSpawnFlags::Animate);
    if (!ExpectTrue(!entities.empty()))
        return {};
    Entity root = Entity {}, part = Entity {};
    for (const auto e: entities) {
        if (const auto* inst = ecs.Get<PrefabInstanceComponent>(e); inst != nullptr && inst->animated)
            root = e;
        if (ecs.Get<Components::MorphTargetComponent>(e))
            part = e;
    }
    if (!ExpectTrue(root != Entity {} && part != Entity {}))
        return {};
    auto* animator                 = ecs.Attach(root, Animation::AnimatorComponent {.prefabAsset = asset->hash});
    if (!ExpectTrue(animator != nullptr))
        return {};
    animator->currentTrackTime     = .375f;
    animator->currentPlaybackSpeed = 1.25f;
    auto* morph                    = ecs.Get<Components::MorphTargetComponent>(part);
    morph->weights                 = {.42f, 0, 0, 0};
    const auto jointOffset         = ecs.Get<Components::SkeletalMeshComponent>(part)->jointOffset;
    ExpectTrue(jointOffset >= 7);
    const auto materialKey = ecs.Get<Components::MeshComponent>(part)->materialAsset;
    // The part carries the buffers it draws; there is no key to look a mesh up
    // by any more, so the assertions read the component.
    const auto original = ecs.Get<Components::MeshComponent>(part)->buffers;
    if (!ExpectTrue(original.Valid()))
        return {};
    // Two primitives no longer collapse onto one shared key: each part owns
    // the buffers its importer uploaded, and the recovery path replaces both.
    if (mode == RecoveryExercise::InitialFrame) {
        const std::array<Mat4x4, 1> palette {Mat4x4::Identity()};
        ExpectTrue(gfx.UpdateJointMatrices(jointOffset, palette).HasValue());
        ExpectTrue(engine->Tick(1.f / 60.f).HasValue());
        engine->ClearScene();
        assets.ClearCache();
        for (const auto texture: asset->textures)
            gfx.UnloadTexture(texture);
        return {};
    }
    const std::array<float, 12> scratchData {};
    const BufferID              scratch = Test::Scene::MakeBuffer(gfx, BufferUsage::SkinScratch, std::as_bytes(std::span(scratchData)), sizeof(float));
    if (!ExpectTrue(scratch != BufferID {}))
        return {};
    ecs.Get<Components::SkeletalMeshComponent>(part)->skinnedScratch     = scratch;
    ecs.Get<Components::SkeletalMeshComponent>(part)->scratchVertexCount = 3;
    const auto oldOffset                                                 = morph->offset;
    const auto oldRevision                                               = asset->gpuRevision;
    const auto oldTextures                                               = asset->textures;
    // Fail after GPU upload, at commit validation. The old publication
    // and ownership manifest must remain usable and retryable.
    Println("    [recovery] validating failed commit and retry");
    auto incompatible                           = *doc;
    incompatible.primitives[0].activeMorphCount = 0;
    incompatible.primitives[0].morphDeltas.clear();
    ExpectTrue(!GLTF::RebuildGPUResources(*engine.Get(), incompatible, *asset, {.buildBLAS = false}).has_value());
    ExpectEq(asset->gpuRevision, oldRevision);
    ExpectEq(asset->textures.size(), oldTextures.size());
    ExpectEq(asset->textures[0], oldTextures[0]);
    ExpectTrue(gfx.UpdateBuffer(scratch, scratchData).HasValue());
    ExpectEq(ecs.Get<Components::MeshComponent>(part)->buffers, original);
    ExpectEq(morph->offset, oldOffset);
    ExpectTrue(GLTF::RebuildGPUResources(*engine.Get(), *doc, *asset, {.buildBLAS = false}).has_value());
    ExpectTrue(asset->gpuRevision != oldRevision);
    ExpectTrue(asset->textures[0] != oldTextures[0]);
    ExpectTrue(morph->offset != oldOffset);
    ExpectEq(morph->weights.x, .42f);
    ExpectEq(animator->currentTrackTime, .375f);
    ExpectEq(animator->currentPlaybackSpeed, 1.25f);
    ExpectEq(ecs.Get<Components::SkeletalMeshComponent>(part)->jointOffset, jointOffset);
    ExpectTrue(ecs.Get<Components::MeshComponent>(part)->buffers != original);
    const auto newMaterialKey = ecs.Get<Components::MeshComponent>(part)->materialAsset;
    ExpectTrue(newMaterialKey != materialKey);
    ExpectTrue(gfx.GetMaterial(newMaterialKey).HasValue());
    ExpectTrue(!gfx.GetMaterial(materialKey).HasValue());
    ExpectEq(ecs.Get<Components::SkeletalMeshComponent>(part)->skinnedScratch, BufferID {});
    const std::array<std::byte, 4> bytes {};
    ExpectTrue(!gfx.UpdateBuffer(scratch, bytes).HasValue());
    // Replacing GPU resources with a stale revision must not retire anything.
    const auto                            now = ecs.Get<Components::MeshComponent>(part)->buffers;
    std::array<PrefabPartGPUInfo, 2> stale {};
    for (size_t i = 0; i < stale.size(); ++i) {
        const auto key    = std::string("recover.gltf#part") + std::to_string(i);
        const auto meshID = assets.AssetHash(std::string_view(key));
        stale[i]          = {
            .meshKey          = meshID,
            .mesh             = now,
            .material         = newMaterialKey,
            .morphOffset      = morph->offset,
            .activeMorphCount = 1
        };
    }
    ExpectTrue(
        !assets
             .ReplacePrefabGPUResources(
                 COM::InChain(
                     PrefabGPUReplacementInfo {
                         .hash = asset->hash, .expectedRevision = oldRevision, .parts = stale
                     }
                 )
             )
             .HasValue()
    );
    // With a current revision the same descriptor is still rejected:
    // it borrows buffers/material IDs that commit would retire.
    ExpectTrue(
        !assets
             .ReplacePrefabGPUResources(
                 COM::InChain(
                     PrefabGPUReplacementInfo {
                         .hash = asset->hash, .expectedRevision = asset->gpuRevision, .parts = stale
                     }
                 )
             )
             .HasValue()
    );
    ExpectEq(ecs.Get<Components::MeshComponent>(part)->buffers, now);
    ExpectEq(ecs.Get<Components::MeshComponent>(part)->materialAsset, newMaterialKey);
    const auto preResetMorphOffset = morph->offset;
    const auto preResetRevision    = asset->gpuRevision;
    Println("    [recovery] recreating graphics device");
    const auto generation = engine->Graphics()->DeviceGeneration();
    if (!ExpectTrue(engine->Graphics()->RecreateGraphicsDevice().HasValue()))
        return {};
    ExpectEq(engine->Graphics()->DeviceGeneration(), generation + 1);
    // Virtualized GPU handles survive recreation automatically without calling RebuildGPUResources.
    ExpectTrue(assets.DescribePrefab(asset->hash).HasValue());
    ExpectEq(assets.DescribePrefab(asset->hash).Value().gpuRevision, preResetRevision);
    ExpectEq(ecs.Get<Components::MeshComponent>(part)->buffers, now);
    ExpectEq(ecs.Get<Components::MeshComponent>(part)->materialAsset, newMaterialKey);
    ExpectTrue(gfx.GetMaterial(newMaterialKey).HasValue());
    ExpectEq(morph->offset, preResetMorphOffset);
    ExpectEq(animator->currentTrackTime, .375f);
    ExpectEq(morph->weights.x, .42f);
    ExpectEq(ecs.Get<Components::SkeletalMeshComponent>(part)->jointOffset, jointOffset);
    {
        const std::array<float, 4> probeDelta {1.0f, 1.0f, 1.0f, 1.0f};
        const auto                 probeAlloc = gfx.AllocateMorphDeltas(probeDelta);
        ExpectTrue(probeAlloc.HasValue());
        if (probeAlloc.HasValue()) {
            ExpectTrue(probeAlloc.Value() != preResetMorphOffset);
            gfx.FreeMorphDeltas(probeAlloc.Value(), 1U);
        }
    }
    const std::array<Mat4x4, 1> preRebuildJoints {Mat4x4::Identity()};
    ExpectTrue(gfx.UpdateJointMatrices(jointOffset, preRebuildJoints).HasValue());
    if (mode == RecoveryExercise::RecoveredFrame)
        ExpectTrue(engine->Tick(1.0f / 60.0f).HasValue());
    // Explicit Upload on an already-cached prefab returns a non-owning cache hit.
    {
        const auto cachedUpload = GLTF::Upload(assets, gfx, engine->Simulation(), *doc, {.buildBLAS = false});
        ExpectTrue(cachedUpload.has_value());
        if (cachedUpload.has_value()) {
            ExpectEq(cachedUpload->hash, asset->hash);
            ExpectTrue(!cachedUpload->ownsResources);
        }
    }
    // Explicit between-frame RebuildGPUResources still validates and replaces GPU resources.
    ExpectTrue(!GLTF::RebuildGPUResources(*engine.Get(), incompatible, *asset, {.buildBLAS = false}).has_value());
    ExpectEq(asset->gpuRevision, preResetRevision);
    ExpectTrue(GLTF::RebuildGPUResources(*engine.Get(), *doc, *asset, {.buildBLAS = false}).has_value());
    ExpectTrue(asset->gpuRevision != preResetRevision);
    ExpectEq(animator->currentTrackTime, .375f);
    ExpectEq(morph->weights.x, .42f);
    ExpectEq(ecs.Get<Components::SkeletalMeshComponent>(part)->jointOffset, jointOffset);
    Println("    [recovery] publishing recovered palette");
    const std::array<Mat4x4, 1> joints {Mat4x4::Identity()};
    ExpectTrue(gfx.UpdateJointMatrices(jointOffset, joints).HasValue());
    if (mode == RecoveryExercise::RecoveredFrame)
        ExpectTrue(engine->Tick(1.0f / 60.0f).HasValue());
    Println("    [recovery] checking future instances and cleanup");
    const auto* liveMorph  = ecs.Get<Components::MorphTargetComponent>(part);
    const auto* liveMesh   = ecs.Get<Components::MeshComponent>(part);
    const auto  liveOffset = liveMorph->offset;
    ExpectTrue(liveMesh != nullptr && liveMesh->buffers.Valid());
    ExpectEq(liveMorph->morphDeltaCount, liveMorph->activeCount * liveMesh->buffers.vertexCount);
    const auto future     = Test::Scene::SpawnPrefab(assets, asset->hash, PrefabSpawnFlags::Animate);
    if (ExpectTrue(!future.empty())) {
        for (const auto e: future)
            if (const auto other = ecs.Get<Components::MorphTargetComponent>(e)) {
                ExpectEq(other->offset, liveOffset);
                ExpectEq(other->morphDeltaCount, liveMorph->morphDeltaCount);
                ExpectEq(other->weights.x, .75f);
            }
        for (const auto e: future)
            ecs.Despawn(e);
        if (mode == RecoveryExercise::RecoveredFrame) {
            ExpectTrue(engine->Tick(1.0f / 60.0f).HasValue());
            // Despawning a sibling instance must not free the prefab-owned morph delta range.
            const std::array<float, 4> probeDelta {1.0f, 2.0f, 3.0f, 4.0f};
            const auto                 probeAlloc = gfx.AllocateMorphDeltas(probeDelta);
            ExpectTrue(probeAlloc.HasValue());
            if (probeAlloc.HasValue())
                ExpectTrue(probeAlloc.Value() != liveOffset);
        }
    }
    for (const auto e: entities)
        ecs.Despawn(e);
    assets.ClearCache();
    if (mode == RecoveryExercise::RecoveredFrame) {
        // Clearing the prefab cache releases the shared morph delta range back to the allocator.
        const std::array<float, 4> probeDelta {5.0f, 6.0f, 7.0f, 8.0f};
        const auto                 reclaimed = gfx.AllocateMorphDeltas(probeDelta);
        ExpectTrue(reclaimed.HasValue());
        if (reclaimed.HasValue())
            ExpectEq(reclaimed.Value(), liveOffset);
    }
    for (const auto texture: asset->textures)
        gfx.UnloadTexture(texture);
    return {};
}
struct GLTFAssetsSuite {
    struct Tests {
        std::expected<void, ZHLN::Test::TestFailure> rebuild_preserves_live_state_and_survives_renderer_recreation() {
            return ExerciseGPURecovery(RecoveryExercise::StateOnly);
        }
        std::expected<void, ZHLN::Test::TestFailure> initial_skin_morph_frame() {
            return ExerciseGPURecovery(RecoveryExercise::InitialFrame);
        }
        std::expected<void, ZHLN::Test::TestFailure> recovered_skin_morph_frame() {
            return ExerciseGPURecovery(RecoveryExercise::RecoveredFrame);
        }

        std::expected<void, ZHLN::Test::TestFailure> owns_decoded_skin_animation_morph_material_and_image() {
            using namespace ZHLN;
            using Test::ExpectEq;
            using Test::ExpectTrue;
            auto doc = Fixture("fixture.gltf");
            if (!ExpectTrue(doc.has_value()))
                return {};
            ExpectEq(doc->parts.size(), size_t(1));
            ExpectEq(doc->primitives.size(), size_t(1));
            ExpectEq(doc->skeletons.size(), size_t(1));
            ExpectEq(doc->animations.size(), size_t(1));
            ExpectEq(doc->animations[0].channels.size(), size_t(2));
            ExpectEq(doc->primitives[0].activeMorphCount, 1u);
            ExpectEq(doc->primitives[0].morphDeltas.size(), size_t(12));
            ExpectEq(doc->primitives[0].skins.size(), size_t(3));
            ExpectEq(doc->parts[0].defaultMorphWeights.x, .75f);
            ExpectEq(doc->textures[0].rgba.size(), size_t(4));
            ExpectTrue(doc->primitives[0].material.clearcoat.has_value());
            if (doc->primitives[0].material.clearcoat)
                ExpectEq(doc->primitives[0].material.clearcoat->clearcoatFactor, .8f);
            ExpectEq(doc->primitives[0].material.config.emissive.x, 20.f);
            const std::array<uint8_t, 3> invalid {1, 2, 3};
            ExpectTrue(!GLTF::Decode(invalid, "bad.glb").has_value());
            return {};
        }
        std::expected<void, ZHLN::Test::TestFailure> imports_real_rig_and_its_animation_through_capabilities() {
            using namespace ZHLN;
            using Test::ExpectTrue;
            // Source fixtures must not depend on the worker's current directory,
            // and GLTF::Read reads strictly from a mounted VFS (never raw OS paths).
            const auto assetsDir = std::filesystem::path(ZHLN_TEST_SOURCE_DIR) / "resources/assets";
            const auto path      = assetsDir / "ProceduralAnimationBaseRig.glb";
            FS::VirtualFileSystem vfs;
            if (!ExpectTrue(vfs.MountDirectory(assetsDir.string()).has_value()))
                return {};
            // Negative check: raw OS path must be rejected even though the file exists on disk.
            ExpectTrue(!GLTF::Read(vfs, path.string()).has_value());
            auto doc = GLTF::Read(vfs, "ProceduralAnimationBaseRig.glb");
            if (!doc)
                Println("    glTF rig fixture failed: '{}' (exists={}, error={})", path.string(), std::filesystem::exists(path), doc.error());
            if (!ExpectTrue(doc.has_value()))
                return {};
            ExpectTrue(!doc->parts.empty() && !doc->skeletons.empty() && !doc->animations.empty());
            auto created = Test::Scene::CreateHeadlessEngine("COM glTF rig");
            if (!ExpectTrue(created.has_value()))
                return {};
            auto engine   = std::move(*created);
            auto assetsRef = engine->Services()->Query<IAssetLibrary>();
            auto uploaded = GLTF::Upload(*assetsRef, *engine->Graphics(), engine->Simulation(), *doc, {.buildBLAS = false});
            if (!ExpectTrue(uploaded.has_value()))
                return {};
            auto entities = Test::Scene::SpawnPrefab(*engine, uploaded->hash);
            if (ExpectTrue(!entities.empty())) {
                for (const auto entity: entities)
                    engine->Entities()->Despawn(entity);
            }
            assetsRef->ClearCache();
            for (const auto texture: uploaded->textures)
                engine->Graphics()->UnloadTexture(texture);
            return {};
        }
        std::expected<void, ZHLN::Test::TestFailure> uploads_and_instantiates_without_native_importer_and_rolls_back_failure() {
            using namespace ZHLN;
            using Test::ExpectEq;
            using Test::ExpectTrue;
            auto created = Test::Scene::CreateHeadlessEngine("COM glTF");
            if (!ExpectTrue(created.has_value()))
                return {};
            auto                        engine = std::move(*created);
            auto                        assetsRef = engine->Services()->Query<IAssetLibrary>();
            auto&                       assets    = *assetsRef;
            Test::GraphicsRollbackProbe probe(*engine->Graphics());
            auto                        doc = Fixture("fixture-upload.gltf");
            if (!ExpectTrue(doc.has_value()))
                return {};
            probe.SetFailMaterial(true);
            auto failed = GLTF::Upload(assets, probe, engine->Simulation(), *doc, {.buildBLAS = false});
            ExpectTrue(!failed.has_value());
            ExpectTrue(!assets.HasPrefab(assets.PrefabHash(std::string_view(doc->virtualPath))));
            ExpectTrue(probe.CreatedMeshes() > 0u);
            ExpectEq(probe.CreatedMeshes(), probe.DestroyedMeshes());
            ExpectEq(probe.CreatedTextures(), probe.UnloadedTextures());
            probe.SetFailMaterial(false);
            auto uploaded = GLTF::Upload(assets, probe, engine->Simulation(), *doc, {.buildBLAS = false});
            if (!ExpectTrue(uploaded.has_value()))
                return {};
            auto info = assets.DescribePrefab(uploaded->hash);
            if (!ExpectTrue(info.HasValue()))
                return {};
            ExpectEq(info.Value().skeletonCount, 1u);
            ExpectEq(info.Value().animationCount, 1u);
            ExpectEq(info.Value().partCount, 1u);
            auto entities = Test::Scene::SpawnPrefab(assets, uploaded->hash);
            if (ExpectTrue(!entities.empty()))
                for (const auto entity: entities)
                    engine->Entities()->Despawn(entity);
            const auto root = std::filesystem::temp_directory_path() /
                              ("zahlen-gltf-vfs-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
            std::filesystem::create_directories(root / "models");
            {
                std::ofstream f(root / "models/model.gltf");
                f << Test::GLTFSplitFixture;
            }
            {
                std::ofstream f(root / "models/geometry.bin", std::ios::binary);
                f.write(reinterpret_cast<const char*>(Test::GLTFBinary.data()), Test::GLTFBinary.size());
            }
            {
                std::ofstream f(root / "models/pixel.png", std::ios::binary);
                f.write(reinterpret_cast<const char*>(Test::GLTFPNG.data()), Test::GLTFPNG.size());
            }
            // The library caches; it does not mount. The core VFS overload is
            // the one a cook tool or a test uses to name the bytes.
            FS::VirtualFileSystem vfs;
            if (!ExpectTrue(vfs.MountDirectory(root.string()).has_value()))
                return {};
            auto split = GLTF::Read(vfs, "models/model.gltf");
            if (ExpectTrue(split.has_value())) {
                ExpectEq(split->primitives.size(), doc->primitives.size());
                ExpectEq(split->textures[0].rgba.size(), size_t(4));
            }
            // Unmounted raw OS path must not bypass the VFS boundary.
            ExpectTrue(!GLTF::Read(vfs, (root / "models/model.gltf").string()).has_value());
            ExpectTrue(vfs.UnmountDirectory(root.string()).has_value());
            std::filesystem::remove_all(root);
            auto conflict                        = *doc;
            conflict.options.emissiveFactorScale = 1;
            ExpectTrue(!GLTF::Upload(assets, probe, engine->Simulation(), conflict, {.buildBLAS = false}).has_value());
            const auto count = probe.CreatedMeshes();
            auto       hit   = GLTF::Upload(assets, probe, engine->Simulation(), *doc, {.buildBLAS = false});
            ExpectTrue(hit.has_value() && hit->textures.empty());
            ExpectEq(probe.CreatedMeshes(), count);
            const std::array<PrefabNodeInfo, 2> nodes {{{.name = String64("parent")}, {.name = String64("child"), .parentIndex = 0}}};
            std::array<PrefabJointInfo, 2>      joints {
                {{.name = String64("child"), .parentIndex = 1, .nodeIndex = 1}, {.name = String64("parent"), .nodeIndex = 0}}
            };
            const std::array<PrefabSkeletonInfo, 1> skeletons {{{.name = String64("reverse"), .joints = {0, 2}}}};
            ExpectTrue(
                assets
                    .RegisterPrefab(
                        COM::InChain(PrefabRegistrationInfo {.virtualPath = "reverse-joints", .nodes = nodes, .skeletons = skeletons, .joints = joints})
                    )
                    .HasValue()
            );
            joints[1].parentIndex = 0;
            const auto cyclic = assets.RegisterPrefab(
                COM::InChain(PrefabRegistrationInfo {.virtualPath = "cyclic-joints", .nodes = nodes, .skeletons = skeletons, .joints = joints})
            );
            ExpectTrue(!cyclic.HasValue() && cyclic.Error() == COM::Error::InvalidArgument);
            const auto cubicText = Test::GLTFCubicFixture;
            auto       cubic     = GLTF::Decode({reinterpret_cast<const uint8_t*>(cubicText.data()), cubicText.size()}, "cubic.gltf");
            if (ExpectTrue(cubic.has_value())) {
                ExpectEq(cubic->animations[0].channels[0].keyValues.size(), size_t(2));
                auto cubicAsset = GLTF::Upload(assets, probe, engine->Simulation(), *cubic, {.buildBLAS = false});
                ExpectTrue(cubicAsset.has_value());
                assets.ClearCache();
                if (cubicAsset)
                    for (const auto texture: cubicAsset->textures)
                        probe.Device().UnloadTexture(texture);
            } else
                assets.ClearCache();
            for (const auto texture: uploaded->textures)
                probe.Device().UnloadTexture(texture);
            // Nullable simulation: buildColliders=true with a primitive requesting a
            // mesh collider fails cleanly (and rolls back GPU allocations) without
            // ISimulation; buildColliders=false succeeds even when graphics denies ISimulation.
            if (auto noSimDoc = Fixture("fixture-nosim.gltf"); ExpectTrue(noSimDoc.has_value())) {
                for (auto& prim: noSimDoc->primitives)
                    prim.wantsMeshCollider = true;
                ExpectTrue(!GLTF::Upload(assets, probe, nullptr, *noSimDoc, {.buildBLAS = false, .buildColliders = true}).has_value());
                auto visOnly = GLTF::Upload(assets, probe, nullptr, *noSimDoc, {.buildBLAS = false, .buildColliders = false});
                ExpectTrue(visOnly.has_value());
                assets.ClearCache();
                if (visOnly)
                    for (const auto texture: visOnly->textures)
                        probe.Device().UnloadTexture(texture);
            }
            return {};
        }
    };
};
} // namespace
