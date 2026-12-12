// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#include "helpers/TestScene.hpp"
#include <Scene/Scene.hpp>
#include <TestsFramework.hpp>
#include <Assets/AssetLibrary.hpp>
#include <Assets/SceneResourceCache.hpp>
#include <Assets/TextureCache.hpp>
#include <Zahlen/COM/AssetTypes.hpp>
#include <Zahlen/COM/ITextureCache.hpp>
#include <Zahlen/Render/GeometryPrimitives.hpp>
#include <Zahlen/Render/MeshUpload.hpp>
#include <Zahlen/Render/ResourceScope.hpp>
#include <Zahlen/COM/EngineFactory.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/COM/IAssetImporter.hpp>
#include <Zahlen/COM/IEntityLifecycle.hpp>
#include <Zahlen/COM/IServiceRegistry.hpp>
#include <Zahlen/COM/ISimulation.hpp>
#include <Zahlen/Core/COM/Contract.hpp>
#include <Zahlen/Core/COM/Ref.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/Physics/PhysicsIDs.hpp>
#include <Zahlen/Physics/PhysicsShapes.hpp>
#include <Zahlen/Render/RenderComponents.hpp>
#include <Zahlen/Math/Camera.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <new>
#include <ranges>
#include <toml/SceneTOML.hpp>
#include <vector>
#if defined(ZHLN_TEST_SCENE_DOCUMENTS)
#include <SceneDocument.hpp>
#endif
#include <array>
#include <cmath>

namespace {
// Every suite here needs a host context as well as an engine: prefabs are
// loaded by the host's provider and importer registry, never by the engine.
auto SceneEngine() {
    return ZHLN::Test::Scene::CreateHostEngine("COM scene");
}
struct SceneAssetsSuite {
    struct Tests {
#if defined(ZHLN_TEST_SCENE_DOCUMENTS)
        std::expected<void, ZHLN::Test::TestFailure> document_read_and_com_load_preserve_old_world_on_invalid_input() {
            using namespace ZHLN;
            using Test::ExpectEq;
            using Test::ExpectTrue;
            auto created = SceneEngine();
            if (!ExpectTrue(created.has_value()))
                return {};
            auto session = std::move(*created);
            auto engine  = std::move(session.engine);
            auto& host   = *session.assets;
            const auto      path   = std::filesystem::temp_directory_path() /
                                     ("zahlen-scene-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".toml");
            Scene::Document doc;
            doc.entities.push_back({.name = "logic", .shape = Scene::ShapeKind::Empty});
            doc.entities.push_back({.name = "document_box", .shape = Scene::ShapeKind::Box});
            {
                std::ofstream out(path);
                out << ReflectTOML::Serialize(doc);
            }
            const auto parsed = Tools::ReadSceneDocument(path);
            ExpectTrue(parsed.has_value());
            if (parsed)
                ExpectEq(parsed->entities[0].name, std::string("logic"));
            ExpectTrue(Tools::LoadSceneDocument(*engine.Get(), host, path, {.buildBLAS = false}));
            const auto saved = engine->Entities()->EntitiesWith<Components::SceneSourceComponent>();
            ExpectEq(saved.size(), static_cast<size_t>(2));
            doc.entities.push_back({.shape = Scene::ShapeKind::Prefab, .source = "not/prepared.glb"});
            {
                std::ofstream out(path);
                out << ReflectTOML::Serialize(doc);
            }
            ExpectTrue(!Tools::LoadSceneDocument(*engine.Get(), host, path, {.buildBLAS = false}));
            if (!saved.empty()) {
                ExpectTrue(engine->Entities()->IsAlive(saved[0]));
            }
            {
                std::ofstream out(path);
                out << "not = [ valid";
            }
            ExpectTrue(!Tools::LoadSceneDocument(*engine.Get(), host, path, {.buildBLAS = false}));
            if (!saved.empty()) {
                ExpectTrue(engine->Entities()->IsAlive(saved[0]));
            }
            std::filesystem::remove(path);
            ExpectTrue(!Tools::ReadSceneDocument(path).has_value());
            ExpectTrue(!Tools::ReadSceneDocument("unsupported.xyz").has_value());
            return {};
        }
#endif
        std::expected<void, ZHLN::Test::TestFailure> scene_roundtrip_uses_capabilities_and_preserves_authored_state() {
            using namespace ZHLN;
            using Test::ExpectEq;
            using Test::ExpectTrue;
            auto created = SceneEngine();
            if (!ExpectTrue(created.has_value()))
                return {};
            auto session = std::move(*created);
            auto engine  = std::move(session.engine);
            auto& host   = *session.assets;
            Scene::Document doc;
            doc.camera.position         = {3, 4, 8};
            doc.camera.fov              = 72;
            doc.environment.giIntensity = 2.5f;
            doc.environment.enableRTR   = false;
            doc.environment.skyZenith   = {.1f, .2f, .3f};
            doc.entities.push_back(
                {.name         = "crate",
                 .shape        = Scene::ShapeKind::Box,
                 .halfExtents  = {.4f, .5f, .6f},
                 .transform    = {.position = {0, 3, 0}},
                 .body         = Scene::BodyKind::Dynamic,
                 .startsAsleep = true,
                 .material     = {.baseColor = {.1f, .6f, .9f, 1}, .roughness = .3f, .metallic = .2f},
                 .drawFlags    = DrawFlags::Background}
            );
            doc.entities.push_back({.name = "floor", .shape = Scene::ShapeKind::Plane, .extent = 20, .body = Scene::BodyKind::Static});
            doc.entities.push_back({.name = "trigger", .shape = Scene::ShapeKind::Empty, .transform = {.position = {4, 5, 6}}});
            doc.lights.push_back(
                {.name             = "spot",
                 .type             = "Spot",
                 .direction        = {0, -2, 0},
                 .innerConeRadians = .2f,
                 .outerConeRadians = .6f,
                 .pinned           = true,
                 .baked            = Scene::kBakeOwnsDiffuse}
            );
            const Entity oldCamera = engine->Entities()->UniqueEntity<Components::MainCameraTagComponent>();
            if (oldCamera)
                engine->Entities()->Detach<Components::MainCameraTagComponent>(oldCamera);
            auto instance = Scene::Instantiate(*engine.Get(), doc, host, {.buildBLAS = false});
            if (!instance)
                Println("    Scene instantiate error: {}", instance.error());
            if (!ExpectTrue(instance.has_value()))
                return {};
            ExpectEq(instance->entities.size(), size_t(3));
            ExpectEq(instance->lights.size(), size_t(1));
            // Runtime-only content must not become authored scene content.
            engine->Entities()->Spawn(Components::MeshComponent {});
            engine->Entities()->Spawn(Components::LightComponent {});
            const auto out = Scene::Extract(*engine.Get());
            ExpectEq(out.entities.size(), size_t(3));
            ExpectEq(out.lights.size(), size_t(1));
            ExpectEq(out.camera.position.y, 4.f);
            ExpectEq(out.camera.fov, 72.f);
            ExpectEq(out.environment.giIntensity, 2.5f);
            ExpectEq(out.environment.skyZenith.y, .2f);
            const auto crate = std::find_if(out.entities.begin(), out.entities.end(), [](const auto& e) { return e.name == "crate"; });
            if (ExpectTrue(crate != out.entities.end())) {
                ExpectEq(crate->body, Scene::BodyKind::Dynamic);
                ExpectTrue(crate->startsAsleep);
                ExpectEq(crate->material.roughness, .3f);
                ExpectEq(crate->material.baseColor.y, .6f);
                ExpectEq(crate->drawFlags, DrawFlags::Background);
            }
            const auto trigger = std::find_if(out.entities.begin(), out.entities.end(), [](const auto& e) { return e.name == "trigger"; });
            if (ExpectTrue(trigger != out.entities.end())) {
                ExpectEq(trigger->shape, Scene::ShapeKind::Empty);
                ExpectEq(trigger->transform.position.z, 6.f);
            }
            ExpectEq(out.lights[0].innerConeRadians, .2f);
            ExpectEq(out.lights[0].outerConeRadians, .6f);
            ExpectTrue(out.lights[0].pinned);
            ExpectEq(out.lights[0].baked, Scene::kBakeOwnsDiffuse);
            ExpectEq(out.lights[0].direction.y, -1.f);
            const auto serialized = ReflectTOML::Serialize(out);
            const auto parsed     = ReflectTOML::Parse<Scene::Document>(serialized);
            ExpectTrue(parsed.has_value());
            if (parsed) {
                ExpectEq(parsed->entities.size(), size_t(3));
                ExpectEq(parsed->lights[0].outerConeRadians, .6f);
            }
            engine->ClearScene();
            auto again = Scene::Instantiate(*engine.Get(), out, host, {.buildBLAS = false});
            ExpectTrue(again.has_value());
            if (again)
                ExpectEq(again->entities.size(), size_t(3));
            return {};
        }
        std::expected<void, ZHLN::Test::TestFailure> cached_prefab_bounds_drive_one_kinematic_root_and_survive_extract() {
            using namespace ZHLN;
            using Test::ExpectEq;
            using Test::ExpectTrue;
            auto created = SceneEngine();
            if (!ExpectTrue(created.has_value()))
                return {};
            auto session = std::move(*created);
            auto engine  = std::move(session.engine);
            auto& host   = *session.assets;
            auto& gfx    = *engine->Graphics();
            auto assetsRef = Assets::EnsureAssetLibrary(*engine); auto& assets = *assetsRef;
            Println("    [scene prefab] creating mesh/material");
            const MeshBuffers mesh = Test::Scene::MakeBoxMesh(gfx, {1, 2, 3});
            if (!ExpectTrue(mesh.Valid()))
                return {};
            const MaterialID material = Test::Scene::MakeMat(gfx, MaterialConfig {});
            if (!ExpectTrue(material.IsValid())) {
                ZHLN::MeshUpload::Destroy(gfx, mesh);
                return {};
            }
            std::array<PrefabPartInfo, 2> parts {};
            for (size_t i = 0; i < parts.size(); ++i) {
                parts[i].name          = String64(i ? "leaf2" : "leaf1");
                parts[i].meshAsset     = assets.AssetHash(i ? "scene/mesh2" : "scene/mesh1");
                parts[i].materialAsset = material;
                parts[i].mesh          = mesh;
                parts[i].localMin      = {-1, -2, -3};
                parts[i].localMax      = {1, 2, 3};
            }
            // Both parts alias one mesh and material; cache retirement must deduplicate them.
            Println("    [scene prefab] registering two parts");
            const auto cachedRes = assets.RegisterPrefab(COM::InChain(PrefabRegistrationInfo {.virtualPath = "scene/cached", .parts = parts}));
            if (!ExpectTrue(cachedRes.HasValue())) {
                ZHLN::MeshUpload::Destroy(gfx, mesh);
                return {};
            }
            const uint64_t cached = cachedRes.Value();
            const auto bounds = assets.GetPrefabBounds(cached);
            ExpectTrue(bounds.HasValue());
            if (bounds.HasValue()) {
                ExpectTrue(bounds.Value().hasParts);
                ExpectEq(bounds.Value().min.y, -2.f);
                ExpectEq(bounds.Value().max.z, 3.f);
            }
            ExpectTrue(!assets.GetPrefabBounds(0).HasValue());
            Scene::Document doc;
            doc.entities.push_back(
                {.name           = "door",
                 .shape          = Scene::ShapeKind::Prefab,
                 .source         = "scene/cached",
                 .transform      = {.position = {0, 4, 0}, .scale = {2, 2, 2}},
                 .body           = Scene::BodyKind::Kinematic,
                 .drawFlags      = DrawFlags::Background,
                 .hasAmbientCube = true}
            );
            for (auto& face: doc.entities[0].ambientCube)
                face = {.2f, .3f, .4f, 1};
            Println("    [scene prefab] instantiate");
            const auto instance = Scene::Instantiate(*engine.Get(), doc, host, {.buildBLAS = false});
            if (!instance)
                Println("    Scene prefab error: {}", instance.error());
            if (!ExpectTrue(instance.has_value()))
                return {};
            size_t bodies = 0, meshes = 0;
            for (auto e: instance->entities) {
                if (engine->Entities()->Get<Components::StaticBodyComponent>(e) || engine->Entities()->Get<Components::KinematicBodyComponent>(e) ||
                    engine->Entities()->Get<Components::DynamicBodyComponent>(e) || engine->Entities()->Get<Components::CharacterBodyComponent>(e))
                    ++bodies;
                if (engine->Entities()->Get<Components::MeshComponent>(e)) {
                    ++meshes;
                    const auto* cube = engine->Entities()->Get<Components::AmbientCubeComponent>(e);
                    ExpectTrue(cube && cube->cube[0].y == .3f);
                }
            }
            ExpectEq(bodies, size_t(1));
            ExpectEq(meshes, size_t(2));
            const auto  root    = instance->entities.front();
            const auto* physics = engine->Entities()->Get<Components::KinematicBodyComponent>(root);
            if (ExpectTrue(physics != nullptr)) {
                ExpectTrue(!engine->Simulation()->IsBodyDynamic(physics->bodyID));
                const auto hit = engine->Simulation()->Raycast({1.5, 4, 20}, {0, 0, -1}, 40, Physics::BodyID {});
                // A fallback .5-unit description collider would miss this ray.
                ExpectTrue(hit.hasHit && hit.bodyID == physics->bodyID);
                ExpectTrue(std::abs(hit.position.z - 6.0) < .05);
            }
            Println("    [scene prefab] extract");
            const auto out = Scene::Extract(*engine.Get());
            if (ExpectEq(out.entities.size(), size_t(1))) {
                ExpectEq(out.entities[0].source, std::string("scene/cached"));
                ExpectEq(out.entities[0].body, Scene::BodyKind::Kinematic);
            }
            return {};
        }
        std::expected<void, ZHLN::Test::TestFailure> invalid_dependencies_fail_before_mutating_camera_or_world() {
            using namespace ZHLN;
            using Test::ExpectEq;
            using Test::ExpectTrue;
            auto created = SceneEngine();
            if (!ExpectTrue(created.has_value()))
                return {};
            auto session = std::move(*created);
            auto engine  = std::move(session.engine);
            auto& host   = *session.assets;
            const auto beforeResult = engine->Entities()->EntitiesWith<Components::SceneSourceComponent>();
            const auto before       = beforeResult.size();
            const auto camera       = Scene::Extract(*engine.Get()).camera;
            Scene::Document doc;
            doc.camera.position = {99, 99, 99};
            doc.entities.push_back({.name = "would_spawn", .shape = Scene::ShapeKind::Empty});
            doc.lights.push_back({.type = "NotALightType"});
            auto bad = Scene::Instantiate(*engine.Get(), doc, host, {.buildBLAS = false});
            ExpectTrue(!bad.has_value());
            ExpectEq(engine->Entities()->EntitiesWith<Components::SceneSourceComponent>().size(), before);
            ExpectEq(Scene::Extract(*engine.Get()).camera.position.x, camera.position.x);
            doc.lights.clear();
            doc.entities.push_back({.shape = Scene::ShapeKind::Prefab, .source = "missing/not-loaded.glb"});
            bad = Scene::Instantiate(*engine.Get(), doc, host, {.buildBLAS = false});
            ExpectTrue(!bad.has_value());
            auto assetsRef = Assets::EnsureAssetLibrary(*engine);
            ExpectTrue(!assetsRef->HasPrefab(assetsRef->PrefabHash("missing/not-loaded.glb")));
            ExpectEq(engine->Entities()->EntitiesWith<Components::SceneSourceComponent>().size(), before);
            // A GPU-stage failure after one entity was spawned rolls it back.
            doc.entities.pop_back();
            doc.entities.push_back({.shape = Scene::ShapeKind::Box, .material = {.emissive = {3, 2, 1}}});
            Test::GraphicsRollbackProbe failing(*engine->Graphics());
            failing.SetFailMaterial(true);
            bad = Scene::Instantiate(*engine->Entities(), *assetsRef, failing, *engine->Simulation(), doc, host, {.buildBLAS = false});
            ExpectTrue(!bad.has_value());
            // Despawn is intentionally deferred by IEntities; cleanup remains Core-owned.
            const auto pending = engine->Entities()->EntitiesWith<Components::PendingDestroy>();
            ExpectTrue(!pending.empty());
            ExpectEq(Scene::Extract(*engine.Get()).camera.position.x, camera.position.x);
            return {};
        }

        std::expected<void, ZHLN::Test::TestFailure> scene_instantiate_autoloads_uncached_prefab_through_registered_importer() {
            using namespace ZHLN;
            using Test::ExpectEq;
            using Test::ExpectTrue;

            class SceneMockImporter final: public COM::Implements<SceneMockImporter, IAssetImporter> {
              public:
                uint32_t loadCount          = 0;
                bool     forwardedOpt       = false;
                bool     receivedSimulation = false;

                auto FormatName() const noexcept -> COM::StringView override {
                    return COM::StringView("scenemock");
                }

                auto LoadFromBytes(
                    IAssetFileProvider*, IAssetLibrary*, IGraphicsDevice*, ISimulation*, COM::Span<const std::byte>, COM::StringView, const COM::ChainInNode*
                ) noexcept -> COM::Result<uint64_t, AssetImportError> override {
                    return AssetImportError::UnsupportedFeature;
                }

                auto LoadFromVirtualPath(
                    IAssetFileProvider* files,
                    IAssetLibrary*      assets,
                    IGraphicsDevice*    graphics,
                    ISimulation*        simulation,
                    COM::StringView          virtualPath,
                    const COM::ChainInNode*  options
                ) noexcept -> COM::Result<uint64_t, AssetImportError> override {
                    if (files == nullptr || assets == nullptr || graphics == nullptr)
                        return AssetImportError::InvalidArgument;
                    ++loadCount;
                    if (simulation != nullptr)
                        receivedSimulation = true;
                    const auto optRes = COM::DispatchInChain<AssetImportOptions>(options, [&](const AssetImportOptions& opt) noexcept {
                        if (!opt.buildBLAS)
                            forwardedOpt = true;
                    });
                    if (!optRes.HasValue())
                        return AssetImportError::InvalidArgument;

                    const MeshBuffers mesh = Test::Scene::MakeBoxMesh(*graphics, {0.5f, 0.5f, 0.5f}, false);
                    if (!mesh.Valid())
                        return AssetImportError::AllocationFailed;
                    const AssetID meshID = assets->AssetHash(virtualPath);

                    const MaterialID mat = Test::Scene::MakeMat(*graphics, MaterialConfig {});
                    if (!mat.IsValid())
                        return AssetImportError::AllocationFailed;

                    const std::array<PrefabNodeInfo, 1> nodes {
                        {{.name = String64("root"), .parentIndex = -1, .localTransform = Mat4x4::Identity(), .hasMesh = false}}
                    };
                    const std::array<PrefabPartInfo, 1> parts {{PrefabPartInfo {
                        .name           = String64("mock_box"),
                        .meshAsset      = meshID,
                        .materialAsset  = mat,
                        .mesh           = mesh,
                        .nodeIndex      = 0,
                        .boundingRadius = 1.0f,
                        .localMin       = {-0.5f, -0.5f, -0.5f},
                        .localMax       = {0.5f, 0.5f, 0.5f},
                    }}};
                    const auto reg = assets->RegisterPrefab(
                        COM::InChain(
                            PrefabRegistrationInfo {
                                .virtualPath         = virtualPath,
                                .emissiveFactorScale = 1.0f,
                                .nodes               = COM::Span<const PrefabNodeInfo>(nodes.data(), nodes.size()),
                                .parts               = COM::Span<const PrefabPartInfo>(parts.data(), parts.size()),
                            }
                        )
                    );
                    if (!reg.HasValue())
                        return AssetImportError::InvalidArgument;
                    return reg.Value();
                }

                void UnloadTextures(IGraphicsDevice*) noexcept override {
                }
            };

            auto created = SceneEngine();
            if (!ExpectTrue(created.has_value()))
                return {};
            auto session = std::move(*created);
            auto engine  = std::move(session.engine);
            auto& host   = *session.assets;

            auto importer = COM::Ref<SceneMockImporter>::Adopt(new (std::nothrow) SceneMockImporter());
            if (!ExpectTrue(static_cast<bool>(importer)))
                return {};
            ExpectTrue(host.Register(importer.Get()).HasValue());

            Scene::Document doc;
            doc.entities.push_back({
                .name      = "autoloaded_prop",
                .shape     = Scene::ShapeKind::Prefab,
                .source    = "props/crate.scenemock",
                .transform = {.position = {2.0f, 1.0f, -3.0f}},
                .body      = Scene::BodyKind::None,
            });

            const auto inst = Scene::Instantiate(*engine.Get(), doc, host, {.buildBLAS = false});
            ExpectTrue(inst.has_value());
            ExpectEq(importer->loadCount, uint32_t {1});
            ExpectTrue(importer->forwardedOpt);
            ExpectTrue(importer->receivedSimulation);
            if (inst.has_value() && ExpectTrue(!inst->entities.empty())) {
                const auto* name = engine->Entities()->Get<Components::NameComponent>(inst->entities[0]);
                ExpectTrue(name != nullptr && std::string_view(name->name) == "autoloaded_prop");
            }

            ExpectTrue(host.Unregister(importer.Get()));
            return {};
        }

        std::expected<void, ZHLN::Test::TestFailure> sdk_resource_scope_tracks_commits_moves_and_respects_device_generation() {
            using namespace ZHLN;
            using Test::ExpectEq;
            using Test::ExpectTrue;
            auto created = SceneEngine();
            if (!ExpectTrue(created.has_value()))
                return {};
            auto  engine = std::move(created->engine);
            auto& gfx    = *engine->Graphics();
            const auto box = GeometryPrimitives::MakeBox(FVec3 {0.5f, 0.5f, 0.5f});
            const std::array<std::byte, 4> pixel {std::byte {0xff}, std::byte {0x80}, std::byte {0x40}, std::byte {0xff}};

            // 1. Device-bound scope releases meshes, materials, and textures on destruction;
            //    move construction transfers ownership without double-free.
            Test::GraphicsRollbackProbe probe(gfx);
            IGraphicsDevice&       probeGfx = probe;
            const MaterialID            matA     = HashMaterialID("sdk_scope_mat_a");
            {
                ResourceScope initial(probeGfx);
                const auto mesh = MeshUpload::Upload(
                    probeGfx, MeshUpload::Streams::From(box.positions, box.indices, box.tangentFrames, box.surfaces)
                );
                ExpectTrue(mesh.HasValue() && mesh.Value().Valid());
                initial.Track(mesh.Value());
                initial.Track(MeshBuffers {}); // empty ignored
                ExpectTrue(probeGfx.RegisterMaterial(matA, MaterialConfig::Basic()).HasValue());
                initial.Track(matA);
                initial.Track(MaterialID {}); // invalid ignored
                const auto tex = probeGfx.CreateTexture({1, 1}, pixel);
                ExpectTrue(tex.HasValue());
                initial.Track(tex.Value());
                initial.Track(TextureID {}); // invalid ignored
                ExpectEq(initial.MeshCount(), size_t {1});
                ExpectEq(initial.MaterialCount(), size_t {1});
                ExpectEq(initial.TextureCount(), size_t {1});

                ResourceScope moved(std::move(initial));
                ExpectTrue(initial.Empty());
                ExpectEq(moved.MeshCount(), size_t {1});
                ExpectEq(probe.DestroyedMeshes(), uint32_t {0});
                ExpectEq(probe.UnloadedTextures(), uint32_t {0});
            }
            ExpectTrue(probe.CreatedMeshes() > 0u);
            ExpectEq(probe.CreatedMeshes(), probe.DestroyedMeshes());
            ExpectEq(probe.CreatedTextures(), uint32_t {1});
            ExpectEq(probe.UnloadedTextures(), uint32_t {1});
            ExpectTrue(!gfx.GetMaterial(matA).HasValue());

            // 2. Commit() disarms release.
            const auto createdBeforeCommit = probe.CreatedMeshes();
            MeshBuffers committedMesh {};
            {
                ResourceScope scope(probeGfx);
                const auto uploaded = MeshUpload::Upload(
                    probeGfx, MeshUpload::Streams::From(box.positions, box.indices, box.tangentFrames, box.surfaces)
                );
                ExpectTrue(uploaded.HasValue());
                committedMesh = scope.Track(uploaded.Value());
                ExpectTrue(committedMesh.Valid());
                scope.Commit();
                ExpectTrue(scope.Empty());
            }
            ExpectEq(probe.DestroyedMeshes(), createdBeforeCommit);
            MeshUpload::Destroy(probeGfx, committedMesh);
            ExpectEq(probe.CreatedMeshes(), probe.DestroyedMeshes());

            // 3. Device-bound scope checks DeviceGeneration(): after device recreation,
            //    stale handles are dropped without touching the new device's resources.
            const MaterialID matB = HashMaterialID("sdk_scope_mat_b");
            ResourceScope engineScope(*engine->Graphics());
            const auto genBefore = engine->Graphics()->DeviceGeneration();
            ExpectEq(engineScope.DeviceGeneration(), genBefore);
            ExpectTrue(engineScope.MatchesDevice());
            const auto uploadedOld = MeshUpload::Upload(
                gfx, MeshUpload::Streams::From(box.positions, box.indices, box.tangentFrames, box.surfaces)
            );
            ExpectTrue(uploadedOld.HasValue());
            const auto oldMesh = engineScope.Track(uploadedOld.Value());
            ExpectTrue(oldMesh.Valid());
            ExpectTrue(gfx.RegisterMaterial(matB, MaterialConfig::Basic()).HasValue());
            engineScope.Track(matB);

            ExpectTrue(engine->Graphics()->RecreateGraphicsDevice().HasValue());
            ExpectTrue(!engineScope.MatchesDevice());
            // Re-register the same MaterialID on the new device; releasing the stale scope
            // must NOT unregister the new generation's material.
            ExpectTrue(engine->Graphics()->RegisterMaterial(matB, MaterialConfig::Basic()).HasValue());
            engineScope.Release();
            ExpectTrue(engineScope.Empty());
            ExpectTrue(engine->Graphics()->GetMaterial(matB).HasValue());
            engine->Graphics()->UnregisterMaterial(matB);
            return {};
        }

        std::expected<void, ZHLN::Test::TestFailure> graphics_device_joint_morph_and_environment_free_seams() {
            using namespace ZHLN;
            using Test::ExpectTrue;
            auto created = SceneEngine();
            if (!ExpectTrue(created.has_value()))
                return {};
            auto  session = std::move(*created);
            auto  engine  = std::move(session.engine);
            auto& gfx     = *engine->Graphics();

            // Zero-count frees are documented safe no-ops.
            gfx.FreeJoints(0, 0);
            gfx.FreeMorphDeltas(0, 0);

            const auto joints = gfx.AllocateJoints(16);
            if (ExpectTrue(joints.HasValue())) {
                gfx.FreeJoints(joints.Value(), 16);
            }
            const auto jointsAgain = gfx.AllocateJoints(16);
            if (ExpectTrue(jointsAgain.HasValue())) {
                gfx.FreeJoints(jointsAgain.Value(), 16);
            }

            // AllocateMorphDeltas takes flat float4 delta elements; FreeMorphDeltas count is vec4 slots (size / 4).
            const std::array<float, 12> deltas {
                1.0f, 0.0f, 0.0f, 0.0f,
                0.0f, 1.0f, 0.0f, 0.0f,
                0.0f, 0.0f, 1.0f, 0.0f
            };
            const auto morph = gfx.AllocateMorphDeltas(deltas);
            if (ExpectTrue(morph.HasValue())) {
                gfx.FreeMorphDeltas(morph.Value(), static_cast<uint32_t>(deltas.size() / 4));
            }

            // Clearing environment radiance succeeds on a null or live device.
            ExpectTrue(gfx.ClearEnvironmentRadiance().HasValue());
            return {};
        }

        std::expected<void, ZHLN::Test::TestFailure> shared_morph_target_despawn_and_clear_scene_safe() {
            using namespace ZHLN;
            using Test::ExpectTrue;
            auto created = SceneEngine();
            if (!ExpectTrue(created.has_value()))
                return {};
            auto  session  = std::move(*created);
            auto  engine   = std::move(session.engine);
            auto& gfx      = *engine->Graphics();
            auto& entities = *engine->Entities();

            const std::array<float, 16> deltas {};
            const auto                  morph = gfx.AllocateMorphDeltas(deltas);
            if (!ExpectTrue(morph.HasValue()))
                return {};
            const uint32_t slotCount = static_cast<uint32_t>(deltas.size() / 4);

            // Two entities intentionally share the same morph delta allocation (prefab-owned).
            const Entity e1 = entities.CreateEntity();
            const Entity e2 = entities.CreateEntity();
            const Components::MorphTargetComponent shared {
                .offset          = morph.Value(),
                .morphDeltaCount = slotCount,
                .activeCount     = 1,
                .weights         = {0.5f, 0.0f, 0.0f, 0.0f}
            };
            ExpectTrue(entities.Attach(e1, shared) != nullptr);
            ExpectTrue(entities.Attach(e2, shared) != nullptr);

            // Despawning the first entity and clearing the second must not free/double-free
            // the shared prefab-owned morph slab.
            entities.Despawn(e1);
            ExpectTrue(engine->Tick(1.0f / 60.0f).HasValue());
            ExpectTrue(!entities.IsAlive(e1));
            ExpectTrue(entities.IsAlive(e2));

            engine->ClearScene();
            ExpectTrue(!entities.IsAlive(e2));

            // Owner releases the slab exactly once.
            gfx.FreeMorphDeltas(morph.Value(), slotCount);
            return {};
        }

        std::expected<void, ZHLN::Test::TestFailure> clear_cache_destroys_prefab_collision_shapes() {
            using namespace ZHLN;
            using Test::ExpectEq;
            using Test::ExpectTrue;
            auto created = SceneEngine();
            if (!ExpectTrue(created.has_value()))
                return {};
            auto  session = std::move(*created);
            auto  engine  = std::move(session.engine);
            auto& gfx     = *engine->Graphics();
            auto assetsRef = Assets::EnsureAssetLibrary(*engine); auto& assets = *assetsRef;
            auto& sim     = *engine->Simulation();

            const MeshBuffers mesh = Test::Scene::MakeBoxMesh(gfx, {1, 1, 1});
            if (!ExpectTrue(mesh.Valid()))
                return {};
            const MaterialID material = Test::Scene::MakeMat(gfx, MaterialConfig {});
            if (!ExpectTrue(material.IsValid())) {
                MeshUpload::Destroy(gfx, mesh);
                return {};
            }

            const std::array<FVec3, 3>    triVerts {{{0.0f, 0.0f, 0.0f}, {2.0f, 0.0f, 0.0f}, {0.0f, 2.0f, 0.0f}}};
            const std::array<uint32_t, 3> triIdx {0, 1, 2};
            const auto                    primaryShape = sim.CreateTriangleMeshShape(triVerts, triIdx);
            const auto                    extraShape   = sim.CreateTriangleMeshShape(triVerts, triIdx);
            if (!ExpectTrue(primaryShape.HasValue() && primaryShape.Value().IsValid() &&
                            extraShape.HasValue() && extraShape.Value().IsValid())) {
                if (primaryShape.HasValue()) sim.DestroyTriangleMeshShape(primaryShape.Value());
                if (extraShape.HasValue()) sim.DestroyTriangleMeshShape(extraShape.Value());
                MeshUpload::Destroy(gfx, mesh);
                return {};
            }

            // Two parts alias primaryShape (one via a compound with extraShape)
            // so append-only deduplication and compound tracking are both exercised.
            std::array<PrefabPartInfo, 2> parts {};
            parts[0].name                    = String64("tri_a");
            parts[0].meshAsset               = assets.AssetHash("scene/tri_mesh_a");
            parts[0].materialAsset           = material;
            parts[0].mesh                    = mesh;
            parts[0].localMin                = {0, 0, 0};
            parts[0].localMax                = {2, 2, 0};
            parts[0].collision               = primaryShape.Value();
            parts[1]                         = parts[0];
            parts[1].name                    = String64("tri_b");
            parts[1].meshAsset               = assets.AssetHash("scene/tri_mesh_b");
            parts[1].additionalMeshCollision = extraShape.Value();

            const auto prefabRes = assets.RegisterPrefab(COM::InChain(PrefabRegistrationInfo {
                .virtualPath = "scene/mesh_collision_tri",
                .parts       = parts
            }));
            if (!ExpectTrue(prefabRes.HasValue())) {
                sim.DestroyTriangleMeshShape(primaryShape.Value());
                sim.DestroyTriangleMeshShape(extraShape.Value());
                MeshUpload::Destroy(gfx, mesh);
                return {};
            }
            const uint64_t prefab = prefabRes.Value();

            // A live body created directly from CollisionShapeID keeps an internal Jolt RefConst<Shape>.
            const auto liveBody = sim.CreateStaticBody(primaryShape.Value());
            ExpectTrue(liveBody.HasValue());

            // ClearCache destroys both top-level and compound CollisionShapeIDs from Physics::ShapeCache.
            assets.ClearCache();
            const auto reusedPrimary = sim.CreateStaticBody(primaryShape.Value());
            ExpectTrue(!reusedPrimary.HasValue());
            if (!reusedPrimary.HasValue()) {
                ExpectEq(reusedPrimary.Error(), COM::Error::AssetNotCached);
            }
            const auto reusedExtra = sim.CreateStaticBody(extraShape.Value());
            ExpectTrue(!reusedExtra.HasValue());
            if (!reusedExtra.HasValue()) {
                ExpectEq(reusedExtra.Error(), COM::Error::AssetNotCached);
            }

            // Existing body survives ClearCache and remains raycastable.
            sim.Step(1.0f / 60.0f);
            const auto hit = sim.Raycast({0.25, 0.25, 5.0}, {0.0f, 0.0f, -1.0f}, 10.0f, {});
            ExpectTrue(hit.hasHit);
            if (liveBody.HasValue()) {
                ExpectEq(hit.bodyID, Physics::BodyID(liveBody.Value()));
            }

            // Subsequent ClearCache on an empty cache is a safe no-op.
            assets.ClearCache();
            return {};
        }

        std::expected<void, ZHLN::Test::TestFailure> entity_lifecycle_cleanup_callbacks_order_and_reentrancy() {
            using namespace ZHLN;
            using Test::ExpectEq;
            using Test::ExpectTrue;
            auto created = SceneEngine();
            if (!ExpectTrue(created.has_value()))
                return {};
            auto session = std::move(*created);
            auto engine  = std::move(session.engine);

            auto lifecycle = COM::Ref<IEntityLifecycle>::Adopt(
                static_cast<IEntityLifecycle*>(engine->QueryInterface(COM::InterfaceIdOf<IEntityLifecycle>()))
            );
            if (!ExpectTrue(static_cast<bool>(lifecycle)))
                return {};

            // Null callback fails with NullArgument; zero/unknown removal is a no-op.
            const auto nullReg = lifecycle->AddCleanupCallback(nullptr, nullptr);
            ExpectTrue(!nullReg.HasValue() && nullReg.Error() == COM::Error::NullArgument);
            lifecycle->RemoveCleanupCallback(0);
            lifecycle->RemoveCleanupCallback(999999);

            struct ProbeState {
                IEntities*       entities       = nullptr;
                IEntityLifecycle* lifecycle     = nullptr;
                Entity                parent         {};
                Entity                child          {};
                Entity                survivor       {};
                uint32_t              despawnCalls   = 0;
                uint32_t              clearAllCalls  = 0;
                bool                  sawParentName  = false;
                bool                  sawChildName   = false;
                bool                  sawSurvivorOnClear = false;
                bool                  clearSpanEmpty = false;
                uint64_t              tokenToRemove  = 0;
                uint64_t              lateToken      = 0;
                uint32_t              removedCalls   = 0;
                uint32_t              lateCalls      = 0;
            } state {.entities = engine->Entities(), .lifecycle = lifecycle.Get()};

            auto removedCb = +[](void* ud, COM::Span<const Entity>, bool) noexcept {
                ++static_cast<ProbeState*>(ud)->removedCalls;
            };
            auto mainCb = +[](void* ud, COM::Span<const Entity> pending, bool clearAll) noexcept {
                auto* s = static_cast<ProbeState*>(ud);
                if (!clearAll) {
                    ++s->despawnCalls;
                    for (size_t i = 0; i < pending.size; ++i) {
                        const Entity e = pending.data[i];
                        if (e == s->parent) {
                            const auto* name = s->entities->Get<Components::NameComponent>(e);
                            s->sawParentName = (name != nullptr && std::string_view(name->name.c_str()) == "parent");
                        }
                        if (e == s->child) {
                            const auto* name = s->entities->Get<Components::NameComponent>(e);
                            s->sawChildName  = (name != nullptr && std::string_view(name->name.c_str()) == "child");
                        }
                    }
                    // Re-entrantly remove a sibling listener (must take effect immediately)
                    // and register a new listener (must wait until the next cleanup event).
                    if (s->tokenToRemove != 0) {
                        s->lifecycle->RemoveCleanupCallback(s->tokenToRemove);
                        s->tokenToRemove = 0;
                    }
                    if (s->lateToken == 0) {
                        auto reg = s->lifecycle->AddCleanupCallback(
                            +[](void* innerUd, COM::Span<const Entity>, bool) noexcept {
                                ++static_cast<ProbeState*>(innerUd)->lateCalls;
                            },
                            s
                        );
                        if (reg.HasValue())
                            s->lateToken = reg.Value();
                    }
                } else {
                    ++s->clearAllCalls;
                    s->clearSpanEmpty = (pending.size == 0);
                    const auto* name  = s->entities->Get<Components::NameComponent>(s->survivor);
                    s->sawSurvivorOnClear = (name != nullptr && std::string_view(name->name.c_str()) == "survivor");
                }
            };

            const auto mainTok = lifecycle->AddCleanupCallback(mainCb, &state);
            const auto remTok  = lifecycle->AddCleanupCallback(removedCb, &state);
            if (!ExpectTrue(mainTok.HasValue() && remTok.HasValue()))
                return {};
            state.tokenToRemove = remTok.Value();

            auto& entities = *engine->Entities();
            state.parent   = entities.CreateEntity();
            state.child    = entities.CreateEntity();
            state.survivor = entities.CreateEntity();
            ExpectTrue(entities.Attach(state.parent, Components::NameComponent {String64("parent")}) != nullptr);
            ExpectTrue(entities.Attach(state.child, Components::NameComponent {String64("child")}) != nullptr);
            ExpectTrue(entities.Attach(state.child, Components::HierarchyComponent {.parent = state.parent}) != nullptr);
            ExpectTrue(entities.Attach(state.survivor, Components::NameComponent {String64("survivor")}) != nullptr);

            entities.Despawn(state.parent);
            ExpectTrue(engine->Tick(1.0f / 60.0f).HasValue());

            ExpectEq(state.despawnCalls, 1u);
            ExpectTrue(state.sawParentName);
            ExpectTrue(state.sawChildName);
            ExpectEq(state.removedCalls, 0u);
            ExpectEq(state.lateCalls, 0u);
            ExpectTrue(!entities.IsAlive(state.parent));
            ExpectTrue(!entities.IsAlive(state.child));
            ExpectTrue(entities.IsAlive(state.survivor));

            // ClearScene notifies with clearAll == true, empty span, components still readable,
            // and now invokes the callback added during the previous pass.
            engine->ClearScene();
            ExpectEq(state.clearAllCalls, 1u);
            ExpectTrue(state.clearSpanEmpty);
            ExpectTrue(state.sawSurvivorOnClear);
            ExpectEq(state.lateCalls, 1u);
            ExpectEq(state.removedCalls, 0u);

            // Removing twice is a safe no-op.
            lifecycle->RemoveCleanupCallback(mainTok.Value());
            lifecycle->RemoveCleanupCallback(mainTok.Value());
            if (state.lateToken != 0)
                lifecycle->RemoveCleanupCallback(state.lateToken);
            engine->ClearScene();
            ExpectEq(state.clearAllCalls, 1u);
            ExpectEq(state.lateCalls, 1u);
            return {};
        }

        std::expected<void, ZHLN::Test::TestFailure> unload_prefab_releases_single_prefab_and_unshared_shapes() {
            using namespace ZHLN;
            using Test::ExpectFalse;
            using Test::ExpectTrue;

            auto engineRes = Test::Scene::CreateHeadlessEngine("UnloadPrefabTest");
            if (!engineRes || !*engineRes) return {};
            auto  engine    = std::move(*engineRes);
            auto  assetsRef = Assets::EnsureAssetLibrary(*engine);
            auto& assets    = *assetsRef;
            auto& gfx       = *engine->Graphics();
            auto& sim       = *engine->Simulation();

            const std::array<FVec3, 3>    triVerts {{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}}};
            const std::array<uint32_t, 3> triIdx {0, 1, 2};
            const auto sharedShape  = sim.CreateTriangleMeshShape(triVerts, triIdx);
            const auto uniqueShapeA = sim.CreateTriangleMeshShape(triVerts, triIdx);
            const auto uniqueShapeB = sim.CreateTriangleMeshShape(triVerts, triIdx);
            ExpectTrue(sharedShape.HasValue() && uniqueShapeA.HasValue() && uniqueShapeB.HasValue());
            ExpectTrue(sim.HasTriangleMeshShape(sharedShape.Value()));
            ExpectTrue(sim.HasTriangleMeshShape(uniqueShapeA.Value()));
            ExpectTrue(sim.HasTriangleMeshShape(uniqueShapeB.Value()));

            const std::array<std::byte, 36> dummyPos {};
            const auto posA = gfx.CreateBuffer(BufferUsage::Vertex, dummyPos, 12);
            const auto posB = gfx.CreateBuffer(BufferUsage::Vertex, dummyPos, 12);
            const auto tanA = gfx.CreateBuffer(BufferUsage::Vertex, dummyPos, 12);
            const auto tanB = gfx.CreateBuffer(BufferUsage::Vertex, dummyPos, 12);
            const auto sufA = gfx.CreateBuffer(BufferUsage::Vertex, dummyPos, 12);
            const auto sufB = gfx.CreateBuffer(BufferUsage::Vertex, dummyPos, 12);
            ExpectTrue(posA.HasValue() && posB.HasValue() && tanA.HasValue() && tanB.HasValue() && sufA.HasValue() && sufB.HasValue());

            const MeshBuffers meshA {.positions = posA.Value(), .tangentFrames = tanA.Value(), .surfaces = sufA.Value(), .vertexCount = 3};
            const MeshBuffers meshB {.positions = posB.Value(), .tangentFrames = tanB.Value(), .surfaces = sufB.Value(), .vertexCount = 3};
            const auto matA = gfx.CreateMaterial(MaterialConfig::Basic({1, 0, 0, 1}));
            const auto matB = gfx.CreateMaterial(MaterialConfig::Basic({0, 1, 0, 1}));
            ExpectTrue(matA.HasValue() && matB.HasValue());

            // Unregistered materialAsset is rejected with a typed COM::Error.
            const std::array<PrefabPartInfo, 1> badMatParts {{
                {.name = String64("bad"), .meshAsset = assets.AssetHash("bad"), .materialAsset = MaterialID {0xDEADu}, .mesh = meshA},
            }};
            const auto badMatRes = assets.RegisterPrefab(COM::InChain(PrefabRegistrationInfo {
                .virtualPath = "unload/bad_mat.glb", .parts = badMatParts
            }));
            ExpectTrue(!badMatRes.HasValue() && badMatRes.Error() == COM::Error::AssetNotCached);

            // Prefab A has two parts sharing the exact same GPU primitive (meshA) + sharedShape + uniqueShapeA.
            const std::array<PrefabPartInfo, 2> partsA {{
                {.name = String64("a0"), .meshAsset = assets.AssetHash("a0"), .materialAsset = matA.Value(),
                 .mesh = meshA, .collision = sharedShape.Value()},
                {.name = String64("a1"), .meshAsset = assets.AssetHash("a1"), .materialAsset = matA.Value(),
                 .mesh = meshA, .collision = uniqueShapeA.Value()},
            }};
            const std::array<PrefabPartInfo, 1> partsB {{
                {.name = String64("b0"), .meshAsset = assets.AssetHash("b0"), .materialAsset = matB.Value(),
                 .mesh = meshB, .collision = sharedShape.Value(),
                 .additionalMeshCollision = uniqueShapeB.Value()},
            }};
            const auto hashARes = assets.RegisterPrefab(COM::InChain(PrefabRegistrationInfo {
                .virtualPath = "unload/a.glb", .parts = partsA
            }));
            const auto hashBRes = assets.RegisterPrefab(COM::InChain(PrefabRegistrationInfo {
                .virtualPath = "unload/b.glb", .parts = partsB
            }));
            ExpectTrue(hashARes.HasValue() && hashBRes.HasValue());
            if (!hashARes.HasValue() || !hashBRes.HasValue()) return {};
            const uint64_t hashA = hashARes.Value();
            const uint64_t hashB = hashBRes.Value();
            ExpectFalse(assets.UnloadPrefab(assets.PrefabHash("unload/missing.glb")));

            // Inline MaterialConfig spawn slice is no longer accepted (prevents untracked leaks).
            const auto inlineCfg = MaterialConfig::Basic({0.2f, 0.3f, 0.4f, 1.0f});
            ExpectTrue(assets.Instantiate(hashA, COM::InChain(inlineCfg)) == nullptr);

            // Static spawn with forwarded physics modifier slice (CollisionFilter + Sensor) works end-to-end.
            const auto sensorSpawn = assets.InstantiateStatic(
                hashB, Physics::CollisionFilter {}, Physics::Sensor {}
            );
            Test::ExpectEq(sensorSpawn.size(), size_t {1});
            if (!sensorSpawn.empty()) {
                ExpectTrue(engine->Entities()->Get<Components::SensorComponent>(sensorSpawn[0]) != nullptr);
                engine->Entities()->Despawn(sensorSpawn[0]);
            }

            // Unload A: A's mesh buffers, material, and uniqueShapeA are destroyed;
            // sharedShape and B's resources survive because B still references them.
            ExpectTrue(assets.UnloadPrefab(hashA));
            ExpectFalse(assets.HasPrefab(hashA));
            ExpectFalse(assets.UnloadPrefab(hashA));
            ExpectTrue(assets.HasPrefab(hashB));
            ExpectFalse(sim.HasTriangleMeshShape(uniqueShapeA.Value()));
            ExpectTrue(sim.HasTriangleMeshShape(sharedShape.Value()));
            ExpectTrue(sim.HasTriangleMeshShape(uniqueShapeB.Value()));
            ExpectFalse(gfx.GetMaterial(matA.Value()).HasValue());
            ExpectTrue(gfx.GetMaterial(matB.Value()).HasValue());
            ExpectFalse(gfx.UpdateBuffer(posA.Value(), dummyPos).HasValue());
            ExpectTrue(gfx.UpdateBuffer(posB.Value(), dummyPos).HasValue());

            // Unload B: remaining shapes, material, and buffers are destroyed.
            ExpectTrue(assets.UnloadPrefab(hashB));
            ExpectFalse(sim.HasTriangleMeshShape(sharedShape.Value()));
            ExpectFalse(sim.HasTriangleMeshShape(uniqueShapeB.Value()));
            ExpectFalse(gfx.GetMaterial(matB.Value()).HasValue());
            ExpectFalse(gfx.UpdateBuffer(posB.Value(), dummyPos).HasValue());
            return {};
        }

        std::expected<void, ZHLN::Test::TestFailure> prefab_preserves_authored_materials_by_default_and_honors_explicit_override() {
            using namespace ZHLN;
            using Test::ExpectEq;
            using Test::ExpectFalse;
            using Test::ExpectNe;
            using Test::ExpectTrue;

            auto created = SceneEngine();
            if (!ExpectTrue(created.has_value()))
                return {};
            auto  session   = std::move(*created);
            auto  engine    = std::move(session.engine);
            auto& host      = *session.assets;
            auto& gfx       = *engine->Graphics();
            auto  assetsRef = Assets::EnsureAssetLibrary(*engine);
            auto  cacheRef  = Assets::EnsureSceneResourceCache(*engine);
            if (!ExpectTrue(static_cast<bool>(assetsRef) && static_cast<bool>(cacheRef)))
                return {};
            auto& assets = *assetsRef;

            const MeshBuffers mesh = Test::Scene::MakeBoxMesh(gfx, {0.5f, 0.5f, 0.5f});
            const MaterialID  matA = Test::Scene::MakeMat(gfx, MaterialConfig::Basic({0.1f, 0.2f, 0.9f, 1.0f}));
            const MaterialID  matB = Test::Scene::MakeMat(gfx, MaterialConfig::Basic({0.1f, 0.8f, 0.3f, 1.0f}));
            if (!ExpectTrue(mesh.Valid() && matA.IsValid() && matB.IsValid())) {
                ZHLN::MeshUpload::Destroy(gfx, mesh);
                return {};
            }

            const AssetID idA = assets.AssetHash("scene/mat_preserve_a");
            const AssetID idB = assets.AssetHash("scene/mat_preserve_b");
            std::array<PrefabPartInfo, 2> parts {};
            parts[0] = {.name = String64("blue"), .meshAsset = idA, .materialAsset = matA, .mesh = mesh, .localMin = {-1, -1, -1}, .localMax = {1, 1, 1}};
            parts[1] = {.name = String64("green"), .meshAsset = idB, .materialAsset = matB, .mesh = mesh, .localMin = {-1, -1, -1}, .localMax = {1, 1, 1}};
            const auto reg = assets.RegisterPrefab(COM::InChain(PrefabRegistrationInfo {.virtualPath = "scene/two_mat", .parts = parts}));
            if (!ExpectTrue(reg.HasValue())) {
                ZHLN::MeshUpload::Destroy(gfx, mesh);
                return {};
            }

            // Default surface material (even with emissiveVirtualLights = true)
            // must preserve each part's authored material and acquire zero inline
            // override materials from ISceneResourceCache.
            Scene::Document defaultDoc;
            defaultDoc.entities.push_back({
                .name     = "authored_prop",
                .shape    = Scene::ShapeKind::Prefab,
                .source   = "scene/two_mat",
                .body     = Scene::BodyKind::None,
                .material = {.emissiveVirtualLights = true},
            });
            const auto baseMats = cacheRef->Stats().liveMaterialEntries;
            const auto defaultInst = Scene::Instantiate(*engine, defaultDoc, host, {.buildBLAS = false});
            if (!ExpectTrue(defaultInst.has_value()))
                return {};
            ExpectEq(cacheRef->Stats().liveMaterialEntries, baseMats);

            MaterialID seenA {}, seenB {};
            for (const auto e: defaultInst->entities) {
                if (const auto* mc = engine->Entities()->Get<Components::MeshComponent>(e)) {
                    if (mc->meshAsset == idA) seenA = mc->materialAsset;
                    if (mc->meshAsset == idB) seenB = mc->materialAsset;
                }
            }
            ExpectEq(seenA, matA);
            ExpectEq(seenB, matB);

            // ReplacePrefabGPUResources rebinds un-overridden live parts cleanly.
            const MeshBuffers mesh2 = Test::Scene::MakeBoxMesh(gfx, {0.5f, 0.5f, 0.5f});
            const MaterialID  matA2 = Test::Scene::MakeMat(gfx, MaterialConfig::Basic({0.2f, 0.3f, 1.0f, 1.0f}));
            const MaterialID  matB2 = Test::Scene::MakeMat(gfx, MaterialConfig::Basic({0.2f, 0.9f, 0.4f, 1.0f}));
            const std::array<PrefabPartGPUInfo, 2> replacements {{
                {.meshAsset = idA, .mesh = mesh2, .material = matA2},
                {.meshAsset = idB, .mesh = mesh2, .material = matB2},
            }};
            ExpectTrue(assets.ReplacePrefabGPUResources(COM::InChain(PrefabGPUReplacementInfo {
                .hash             = reg.Value(),
                .deviceGeneration = engine->Graphics()->DeviceGeneration(),
                .expectedRevision = 1,
                .parts            = COM::Span<const PrefabPartGPUInfo>(replacements.data(), replacements.size()),
            })).HasValue());
            seenA = {};
            seenB = {};
            for (const auto e: defaultInst->entities) {
                if (const auto* mc = engine->Entities()->Get<Components::MeshComponent>(e)) {
                    if (mc->meshAsset == idA) seenA = mc->materialAsset;
                    if (mc->meshAsset == idB) seenB = mc->materialAsset;
                }
            }
            ExpectEq(seenA, matA2);
            ExpectEq(seenB, matB2);

            // Explicit non-default surface material overrides both parts and
            // releases its cached material when all spawned parts are despawned.
            Scene::Document overrideDoc;
            overrideDoc.entities.push_back({
                .name     = "tinted_prop",
                .shape    = Scene::ShapeKind::Prefab,
                .source   = "scene/two_mat",
                .body     = Scene::BodyKind::None,
                .material = {.baseColor = {1.0f, 0.05f, 0.05f, 1.0f}},
            });
            const auto overrideInst = Scene::Instantiate(*engine, overrideDoc, host, {.buildBLAS = false});
            if (!ExpectTrue(overrideInst.has_value()))
                return {};
            ExpectEq(cacheRef->Stats().liveMaterialEntries, baseMats + 1u);
            MaterialID overrideSeen {};
            for (const auto e: overrideInst->entities) {
                if (const auto* mc = engine->Entities()->Get<Components::MeshComponent>(e)) {
                    ExpectNe(mc->materialAsset, matA2);
                    ExpectNe(mc->materialAsset, matB2);
                    overrideSeen = mc->materialAsset;
                }
            }
            ExpectTrue(overrideSeen.IsValid());
            for (const auto e: overrideInst->entities)
                engine->Entities()->Despawn(e);
            (void)engine->Tick(1.0f / 60.0f);
            ExpectEq(cacheRef->Stats().liveMaterialEntries, baseMats);
            ExpectFalse(gfx.GetMaterial(overrideSeen).HasValue());
            return {};
        }

        std::expected<void, ZHLN::Test::TestFailure> prefab_free_scene_instantiates_without_asset_library() {
            using namespace ZHLN;
            using Test::ExpectEq;
            using Test::ExpectFalse;
            using Test::ExpectTrue;

            auto raw = CreateEngine(COM::InChain(WindowConfig {.headless = true}));
            if (!ExpectTrue(raw.has_value()))
                return {};
            COM::Ref<IEngine> engine = std::move(*raw);
            ExpectFalse(static_cast<bool>(engine->Services()->Query<IAssetLibrary>()));

            Scene::Document doc;
            doc.entities.push_back({.name = "box", .shape = Scene::ShapeKind::Box, .halfExtents = {1, 1, 1}, .body = Scene::BodyKind::Static});
            // Sphere ignores halfExtents; zero halfExtents must still validate.
            doc.entities.push_back({.name = "ball", .shape = Scene::ShapeKind::Sphere, .halfExtents = {0, 0, 0}, .extent = 1.5f});
            doc.entities.push_back({.name = "trigger", .shape = Scene::ShapeKind::Empty, .transform = {.position = {1, 2, 3}}});
            doc.lights.push_back({.name = "lamp", .type = "Point", .position = {0, 5, 0}});

            ExpectTrue(Scene::Validate(nullptr, doc).has_value());
            MaterialID boxMat {};
            {
                const auto inst = Scene::Instantiate(*engine, doc, nullptr, {.buildBLAS = false});
                if (!ExpectTrue(inst.has_value()))
                    return {};
                ExpectEq(inst->entities.size(), size_t {3});
                ExpectEq(inst->lights.size(), size_t {1});
                // Without ISceneResourceCache, Instance owns fallback GPU handles
                // (2 distinct primitive meshes + 1 deduplicated material) instead
                // of leaking them via ResourceScope::Commit().
                ExpectEq(inst->fallbackResources.MeshCount(), size_t {2});
                ExpectEq(inst->fallbackResources.MaterialCount(), size_t {1});
                if (const auto* meshComp = engine->Entities()->Get<Components::MeshComponent>(inst->entities[0])) {
                    boxMat = meshComp->materialAsset;
                }
                ExpectTrue(boxMat.IsValid() && engine->Graphics()->GetMaterial(boxMat).HasValue());
            }
            // Dropping Scene::Instance releases its owned fallback materials cleanly.
            ExpectFalse(engine->Graphics()->GetMaterial(boxMat).HasValue());

            // Adding a prefab without IAssetLibrary cleanly fails with PrefabNotFound.
            doc.entities.push_back({.name = "needs_assets", .shape = Scene::ShapeKind::Prefab, .source = "props/crate.glb"});
            const auto valBad = Scene::Validate(nullptr, doc);
            ExpectFalse(valBad.has_value());
            if (!valBad.has_value())
                ExpectEq(valBad.error(), Scene::SceneError::PrefabNotFound);
            const auto instBad = Scene::Instantiate(*engine, doc, nullptr, {.buildBLAS = false});
            ExpectFalse(instBad.has_value());
            if (!instBad.has_value())
                ExpectEq(instBad.error(), Scene::SceneError::PrefabNotFound);
            return {};
        }

        std::expected<void, ZHLN::Test::TestFailure> texture_cache_dedupes_replaces_refcounts_and_syncs_device() {
            using namespace ZHLN;
            using Test::ExpectEq;
            using Test::ExpectFalse;
            using Test::ExpectNe;
            using Test::ExpectTrue;

            auto created = SceneEngine();
            if (!ExpectTrue(created.has_value()))
                return {};
            auto engine = std::move(created->engine);
            auto cache  = Assets::EnsureTextureCache(*engine);
            if (!ExpectTrue(static_cast<bool>(cache)))
                return {};

            std::array<uint32_t, 4 * 4> texels {};
            texels.fill(0xFF3366CCu);

            // Empty name, null chain, mismatched extents, and element/format mismatches rejected.
            ExpectFalse(cache->AcquireTexture("", {4, 4}, texels).HasValue());
            ExpectEq(cache->AcquireTexture("null_chain", nullptr).Error(), COM::Error::NullArgument);
            ExpectFalse(cache->AcquireTexture("bad_ext", {5, 4}, texels).HasValue());
            ExpectEq(cache->AcquireTexture("bad_fmt", {4, 4}, texels, TextureFormat::RGBA32F).Error(), COM::Error::InvalidArgument);
            ExpectEq(cache->CachedCount(), uint32_t {0});

            // Byte-identical re-acquire deduplicates and increments refcount.
            const auto first = cache->AcquireTexture("albedo/brick", {4, 4}, texels);
            const auto dup   = cache->AcquireTexture("albedo/brick", {4, 4}, std::as_bytes(std::span(texels)));
            if (!ExpectTrue(first.HasValue() && dup.HasValue()))
                return {};
            ExpectEq(first.Value(), dup.Value());
            ExpectEq(cache->CachedCount(), uint32_t {1});
            ExpectEq(cache->RefCountOf(first.Value()), uint32_t {2});
            ExpectEq(cache->Find("albedo/brick").ValueOr(TextureID {}), first.Value());

            // Explicit RetainTexture + ReleaseTexture balance.
            ExpectTrue(cache->RetainTexture(first.Value()));
            ExpectEq(cache->RefCountOf(first.Value()), uint32_t {3});
            cache->ReleaseTexture(first.Value());
            ExpectEq(cache->RefCountOf(first.Value()), uint32_t {2});

            // Failed replacement leaves existing mapping untouched.
            ExpectFalse(cache->AcquireTexture("albedo/brick", {8, 8}, texels).HasValue());
            ExpectEq(cache->Find("albedo/brick").ValueOr(TextureID {}), first.Value());

            // Changed pixels allocate a fresh handle; retired handle stays live
            // until existing holders balance ReleaseTexture().
            texels[0] = 0xFFAA11DDu;
            const auto replaced = cache->AcquireTexture("albedo/brick", {4, 4}, texels);
            if (!ExpectTrue(replaced.HasValue()))
                return {};
            ExpectNe(replaced.Value(), first.Value());
            ExpectEq(cache->Find("albedo/brick").ValueOr(TextureID {}), replaced.Value());
            ExpectEq(cache->CachedCount(), uint32_t {2});
            ExpectEq(cache->RefCountOf(first.Value()), uint32_t {2});
            ExpectEq(cache->RefCountOf(replaced.Value()), uint32_t {1});

            cache->ReleaseTexture(first.Value());
            ExpectEq(cache->CachedCount(), uint32_t {2});
            cache->ReleaseTexture(first.Value());
            ExpectEq(cache->CachedCount(), uint32_t {1});
            ExpectEq(cache->RefCountOf(first.Value()), uint32_t {0});
            ExpectEq(cache->Find("albedo/brick").ValueOr(TextureID {}), replaced.Value());

            // HDR 32F and HDR 16F infer format from element type and deduplicate cleanly.
            std::array<float, 2 * 2 * 4> hdr32 {};
            hdr32.fill(2.5f);
            const auto h32a = cache->AcquireTexture("ibl/probe32", {2, 2}, hdr32, MipMode::Single);
            const auto h32b = cache->AcquireTexture(
                "ibl/probe32",
                Texture2DCreateInfo {
                    .extent = {2, 2},
                    .pixels = std::as_bytes(std::span(hdr32)),
                    .format = TextureFormat::RGBA32F,
                    .mips   = MipMode::Single,
                }
            );
            ExpectTrue(h32a.HasValue() && h32b.HasValue() && h32a.Value() == h32b.Value());
            std::array<uint16_t, 2 * 2 * 4> hdr16 {};
            hdr16.fill(0x3C00u);
            const auto h16a = cache->AcquireTexture("lightmap/page0", {2, 2}, hdr16, MipMode::Single);
            const auto h16b = cache->AcquireTexture("lightmap/page0", {2, 2}, hdr16, MipMode::Single);
            ExpectTrue(h16a.HasValue() && h16b.HasValue() && h16a.Value() == h16b.Value());
            ExpectEq(cache->CachedCount(), uint32_t {3});

            // Unified IGraphicsDevice bridges: format inference (incl. PackedRGBA8),
            // unaligned RGBA32F, render texture format validation, chain struct
            // wrappers, and typed buffers.
            static_assert(TexturePixelElement<std::byte>);
            static_assert(TexturePixelElement<uint8_t>);
            static_assert(TexturePixelElement<uint16_t>);
            static_assert(TexturePixelElement<uint32_t>);
            static_assert(TexturePixelElement<PackedRGBA8>);
            static_assert(TexturePixelElement<float>);
            static_assert(TexturePixelElement<FVec4>);
            static_assert(!TexturePixelElement<char>);
            static_assert(!TexturePixelElement<double>);
            static_assert(!TexturePixelElement<int32_t>);
            static_assert(DefaultTextureFormat<uint8_t>() == TextureFormat::RGBA8_SRGB);
            static_assert(DefaultTextureFormat<uint32_t>() == TextureFormat::RGBA8_SRGB);
            static_assert(DefaultTextureFormat<PackedRGBA8>() == TextureFormat::RGBA8_SRGB);
            static_assert(DefaultTextureFormat<std::byte>() == TextureFormat::RGBA8_SRGB);
            static_assert(DefaultTextureFormat<uint16_t>() == TextureFormat::RGBA16F);
            static_assert(DefaultTextureFormat<float>() == TextureFormat::RGBA32F);
            static_assert(DefaultTextureFormat<FVec4>() == TextureFormat::RGBA32F);
            static_assert(TextureElementMatchesFormat<PackedRGBA8>(TextureFormat::RGBA8_SRGB));
            static_assert(TextureElementMatchesFormat<PackedRGBA8>(TextureFormat::RGBA8_UNorm));
            static_assert(!TextureElementMatchesFormat<PackedRGBA8>(TextureFormat::RGBA16F));
            static_assert(!TextureElementMatchesFormat<PackedRGBA8>(TextureFormat::RGBA32F));
            static_assert(std::ranges::contiguous_range<COM::Span<const std::byte>>);
            constexpr auto canCreateTex = []<typename R>() consteval {
                return requires(IGraphicsDevice& d, const R& r) { d.CreateTexture(Extent2D {1, 1}, r); };
            };
            static_assert(canCreateTex.template operator()<std::vector<uint8_t>>());
            static_assert(canCreateTex.template operator()<std::vector<PackedRGBA8>>());
            static_assert(canCreateTex.template operator()<std::array<float, 4>>());
            static_assert(canCreateTex.template operator()<uint16_t[4]>());
            static_assert(canCreateTex.template operator()<COM::Span<const std::byte>>());
            static_assert(!canCreateTex.template operator()<std::vector<double>>());
            static_assert(!canCreateTex.template operator()<char[5]>());

            auto& gfx = *engine->Graphics();
            ExpectEq(gfx.CreateTexture(nullptr).Error(), COM::Error::NullArgument);
            ExpectEq(
                gfx.CreateTexture(Texture2DCreateInfo {
                    .extent = {1, 1},
                    .pixels = COM::Span<const std::byte>(nullptr, 4),
                }).Error(),
                COM::Error::NullArgument
            );
            ExpectEq(gfx.CreateTexture({2, 2}, hdr32, TextureFormat::RGBA8_SRGB).Error(), COM::Error::InvalidArgument);
            ExpectEq(gfx.CreateTexture({2, 2}, hdr16, TextureFormat::RGBA32F).Error(), COM::Error::InvalidArgument);
            ExpectEq(gfx.CreateTexture({4, 4}, texels, TextureFormat::RGBA16F).Error(), COM::Error::InvalidArgument);

            const std::array<PackedRGBA8, 4> packedPixels {
                PackedRGBA8 {.data = 0xFFFFFFFFu},
                PackedRGBA8 {.data = 0xFF0000FFu},
                PackedRGBA8 {.data = 0xFF00FF00u},
                PackedRGBA8 {.data = 0xFFFF0000u},
            };
            const auto packedTex = gfx.CreateTexture({2, 2}, packedPixels, MipMode::Single);
            ExpectTrue(packedTex.HasValue());
            if (packedTex.HasValue()) gfx.UnloadTexture(packedTex.Value());
            ExpectEq(gfx.CreateTexture({2, 2}, packedPixels, TextureFormat::RGBA16F).Error(), COM::Error::InvalidArgument);

            // Unaligned RGBA32F byte span is decoded safely via std::memcpy.
            std::array<std::byte, 1 + 16> unalignedF32 {};
            const auto                    unalignedSpan = std::span(unalignedF32).subspan(1, 16);
            const auto                    f32Tex = gfx.CreateTexture({1, 1}, unalignedSpan, TextureFormat::RGBA32F, MipMode::Single);
            ExpectTrue(f32Tex.HasValue());
            if (f32Tex.HasValue()) gfx.UnloadTexture(f32Tex.Value());

            const auto rtSdr = gfx.CreateRenderTexture({8, 8});
            const auto rtHdr = gfx.CreateRenderTexture({8, 8}, TextureFormat::RGBA16F);
            ExpectTrue(rtSdr.HasValue() && rtHdr.HasValue());
            ExpectEq(gfx.CreateRenderTexture({8, 8}, TextureFormat::RGBA32F).Error(), COM::Error::InvalidArgument);
            ExpectEq(gfx.CreateRenderTexture({8, 8}, TextureFormat::RGBA8_SRGB).Error(), COM::Error::InvalidArgument);
            if (rtSdr.HasValue()) gfx.DestroyRenderTexture(rtSdr.Value());
            if (rtHdr.HasValue()) gfx.DestroyRenderTexture(rtHdr.Value());

            const std::array<VertexPosition, 3> verts {};
            const auto                          vbuf = gfx.CreateBuffer(BufferUsage::Vertex, verts);
            ExpectTrue(vbuf.HasValue());
            if (vbuf.HasValue()) {
                ExpectTrue(gfx.UpdateBuffer(vbuf.Value(), verts).HasValue());
                const auto rawBytes = std::as_bytes(std::span(verts));
                ExpectTrue(gfx.UpdateBuffer(vbuf.Value(), COM::Span<const std::byte>(rawBytes.data(), rawBytes.size())).HasValue());
                gfx.DestroyBuffer(vbuf.Value());
            }

            std::array<std::array<std::byte, 4>, 6> cubeFaces {};
            TextureCubeCreateInfo              cubeInfo {.faceSize = 1};
            for (size_t i = 0; i < 6; ++i) {
                cubeInfo.faces[i] = cubeFaces[i];
            }
            const auto cubeTex = gfx.CreateTextureCube(cubeInfo);
            ExpectTrue(cubeTex.HasValue());
            if (cubeTex.HasValue()) gfx.UnloadTexture(cubeTex.Value());

            ExpectTrue(gfx.SetEnvironmentRadiance(EnvironmentRadianceInfo {
                .rgba   = hdr32,
                .extent = {2, 2},
            }).HasValue());
            ExpectTrue(gfx.ClearEnvironmentRadiance().HasValue());

            // Device recreation clears stale entries without unloading on new device.
            ExpectTrue(engine->Graphics()->RecreateGraphicsDevice().HasValue());
            ExpectEq(cache->CachedCount(), uint32_t {0});
            ExpectFalse(cache->Find("albedo/brick").HasValue());
            ExpectFalse(cache->RetainTexture(replaced.Value()));
            cache->ReleaseTexture(replaced.Value()); // safe no-op after reset
            return {};
        }
    };
};
} // namespace
