// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#include "helpers/TestScene.hpp"
#include <Scene/Scene.hpp>
#include <TestsFramework.hpp>
#include <Zahlen/COM/AssetTypes.hpp>
#include <Zahlen/COM/IAssetImporter.hpp>
#include <Zahlen/Core/COM/Contract.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/Math/Camera.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <new>
#include <toml/SceneTOML.hpp>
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
        std::expected<void, ZHLN::Test::TestFailure> explicit_raster_primitive_policy_survives_device_recreation() {
            using namespace ZHLN;
            using Test::ExpectEq;
            using Test::ExpectTrue;
            auto created = SceneEngine();
            if (!ExpectTrue(created.has_value()))
                return {};
            auto session = std::move(*created);
            auto engine  = std::move(session.engine);
            auto&      graphics  = *engine->Graphics();
            auto&      assets    = *engine->Assets();
            const auto checkMesh = [&](const auto& shape) {
                const auto result = graphics.CreateMesh(COM::InChain(shape), false);
                if (ExpectTrue(result.HasValue())) {
                    ExpectTrue(result.Value().IsValid());
                    graphics.DestroyMesh(result.Value());
                }
            };
            checkMesh(COM::BoxMeshDesc {});
            checkMesh(COM::PlaneMeshDesc {});
            checkMesh(COM::SphereMeshDesc {});
            checkMesh(COM::CylinderMeshDesc {});
            checkMesh(COM::ConeMeshDesc {});
            {
                const auto tet = graphics.CreateTetrahedronMesh(false);
                if (ExpectTrue(tet.HasValue())) {
                    ExpectTrue(tet.Value().IsValid());
                    graphics.DestroyMesh(tet.Value());
                }
            }
            std::vector<Entity> spawned;
            const auto          spawn = [&](const auto& shape) {
                const Entity result = assets.SpawnVisualRaw(COM::InChain(shape), false);
                if (ExpectTrue(result.IsValid()))
                    spawned.push_back(result);
            };
            spawn(COM::BoxMeshDesc {});
            spawn(COM::PlaneMeshDesc {});
            spawn(COM::SphereMeshDesc {});
            spawn(COM::CylinderMeshDesc {});
            spawn(COM::ConeMeshDesc {});
            ExpectEq(spawned.size(), size_t(5));
            // Spawning an identical primitive reuses the same cached AssetID.
            const Entity dupBox = assets.SpawnVisualRaw(COM::InChain(COM::BoxMeshDesc {}), false);
            if (ExpectTrue(dupBox.IsValid())) {
                const auto* firstMesh = engine->Entities()->Get<Components::MeshComponent>(spawned[0]);
                const auto* dupMesh   = engine->Entities()->Get<Components::MeshComponent>(dupBox);
                ExpectTrue(firstMesh && dupMesh && firstMesh->meshAsset == dupMesh->meshAsset);
            }
            // A procedural mesh is geometry: boxes with different materials
            // share one mesh asset, and the material carries the tint.
            const FVec4 gunMetal {0.18f, 0.19f, 0.21f, 1.0f};
            const Entity matBox = assets.SpawnVisualRaw(
                COM::InChain(
                    COM::BoxMeshDesc {.halfExtents = {0.5f, 0.5f, 0.5f}},
                    COM::MaterialConfig {.baseColor = gunMetal, .metallic = 0.7f, .roughness = 0.3f}
                ),
                false
            );
            if (ExpectTrue(matBox.IsValid())) {
                const auto* firstMesh = engine->Entities()->Get<Components::MeshComponent>(spawned[0]);
                const auto* matMesh   = engine->Entities()->Get<Components::MeshComponent>(matBox);
                ExpectTrue(firstMesh && matMesh && firstMesh->meshAsset == matMesh->meshAsset);
                ExpectTrue(firstMesh && matMesh && firstMesh->materialAsset != matMesh->materialAsset);
                if (matMesh) {
                    const auto matCfg = graphics.GetMaterial(matMesh->materialAsset);
                    ExpectTrue(matCfg.HasValue());
                    if (matCfg.HasValue()) {
                        ExpectTrue(std::abs(matCfg.Value().baseColor.x - gunMetal.x) < 1.0e-5f);
                        ExpectTrue(std::abs(matCfg.Value().baseColor.y - gunMetal.y) < 1.0e-5f);
                        ExpectTrue(std::abs(matCfg.Value().baseColor.z - gunMetal.z) < 1.0e-5f);
                    }
                }
            }
            const auto generation = engine->DeviceGeneration();
            ExpectTrue(engine->RecreateGraphicsDevice().HasValue());
            ExpectTrue(engine->DeviceGeneration() > generation);
            for (auto e: spawned) {
                const auto* mesh = engine->Entities()->Get<Components::MeshComponent>(e);
                ExpectTrue(mesh != nullptr);
                if (mesh) {
                    const auto gpuMesh = engine->Graphics()->FindMesh(mesh->meshAsset);
                    ExpectTrue(gpuMesh.HasValue() && gpuMesh.Value().IsValid());
                }
            }
            // Actual renderer recreation, but no draw is submitted by this state test.
            return {};
        }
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
            const auto oldCamera = engine->Entities()->SingletonEntity<Components::MainCameraTagComponent>();
            if (oldCamera.HasValue())
                engine->Entities()->Detach<Components::MainCameraTagComponent>(oldCamera.Value());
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
            auto& assets = *engine->Assets();
            Println("    [scene prefab] creating mesh/material");
            const MeshID mesh = Test::Scene::MakeBoxMesh(gfx, {1, 2, 3});
            if (!ExpectTrue(mesh.IsValid()))
                return {};
            const MaterialID material = Test::Scene::MakeMat(gfx, COM::MaterialConfig {});
            if (!ExpectTrue(material.IsValid())) {
                gfx.DestroyMesh(mesh);
                return {};
            }
            std::array<COM::PrefabPartInfo, 2> parts {};
            for (size_t i = 0; i < parts.size(); ++i) {
                parts[i].name            = String64(i ? "leaf2" : "leaf1");
                parts[i].meshAsset       = assets.AssetHash(i ? "scene/mesh2" : "scene/mesh1");
                parts[i].materialAsset   = assets.MaterialHash(i ? "scene/mat2" : "scene/mat1");
                parts[i].mesh            = mesh;
                parts[i].defaultMaterial = material;
                parts[i].localMin        = {-1, -2, -3};
                parts[i].localMax        = {1, 2, 3};
            }
            // Both parts alias one mesh; cache retirement must deduplicate it.
            Println("    [scene prefab] registering two parts");
            const uint64_t cached = assets.RegisterPrefab(COM::InChain(COM::PrefabRegistrationInfo {.virtualPath = "scene/cached", .parts = parts}));
            if (!ExpectTrue(cached != 0)) {
                gfx.DestroyMesh(mesh);
                return {};
            }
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
            ExpectTrue(!engine->Assets()->HasPrefab(engine->Assets()->PrefabHash("missing/not-loaded.glb")));
            ExpectEq(engine->Entities()->EntitiesWith<Components::SceneSourceComponent>().size(), before);
            // A GPU-stage failure after one entity was spawned rolls it back.
            doc.entities.pop_back();
            doc.entities.push_back({.shape = Scene::ShapeKind::Box, .material = {.emissive = {3, 2, 1}}});
            Test::GraphicsRollbackProbe failing(*engine->Graphics());
            failing.SetFailMaterial(true);
            bad = Scene::Instantiate(*engine->Entities(), *engine->Assets(), failing, *engine->Simulation(), doc, host, {.buildBLAS = false});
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

            class SceneMockImporter final: public COM::Implements<SceneMockImporter, COM::IAssetImporter> {
              public:
                uint32_t loadCount    = 0;
                bool     forwardedOpt = false;

                auto FormatName() const noexcept -> COM::StringView override {
                    return COM::StringView("scenemock");
                }

                auto LoadFromBytes(
                    COM::IAssetFileProvider*, COM::IAssetLibrary*, COM::IGraphicsDevice*, COM::Span<const std::byte>, COM::StringView, const COM::ChainInNode*
                ) noexcept -> COM::Result<uint64_t, COM::AssetImportError> override {
                    return COM::AssetImportError::UnsupportedFeature;
                }

                auto LoadFromVirtualPath(
                    COM::IAssetFileProvider* files,
                    COM::IAssetLibrary*      assets,
                    COM::IGraphicsDevice*    graphics,
                    COM::StringView          virtualPath,
                    const COM::ChainInNode*  options
                ) noexcept -> COM::Result<uint64_t, COM::AssetImportError> override {
                    if (files == nullptr || assets == nullptr || graphics == nullptr)
                        return COM::AssetImportError::InvalidArgument;
                    ++loadCount;
                    const auto optRes = COM::DispatchInChain<COM::AssetImportOptions>(options, [&](const COM::AssetImportOptions& opt) noexcept {
                        if (!opt.buildBLAS)
                            forwardedOpt = true;
                    });
                    if (!optRes.HasValue())
                        return COM::AssetImportError::InvalidArgument;

                    const MeshID mesh = Test::Scene::MakeBoxMesh(*graphics, {0.5f, 0.5f, 0.5f}, false);
                    if (!mesh.IsValid())
                        return COM::AssetImportError::AllocationFailed;
                    const AssetID meshID = assets->AssetHash(virtualPath);
                    if (const auto reg = graphics->RegisterMesh(meshID, mesh); !reg.HasValue())
                        return COM::AssetImportError::GraphicsError;

                    const MaterialID mat = Test::Scene::MakeMat(*graphics, COM::MaterialConfig {});
                    if (!mat.IsValid())
                        return COM::AssetImportError::AllocationFailed;
                    const MaterialID matID = assets->MaterialHash("scenemock://mat");

                    const std::array<COM::PrefabNodeInfo, 1> nodes {
                        {{.name = String64("root"), .parentIndex = -1, .localTransform = Mat4x4::Identity(), .hasMesh = false}}
                    };
                    const std::array<COM::PrefabPartInfo, 1> parts {{COM::PrefabPartInfo {
                        .name            = String64("mock_box"),
                        .meshAsset       = meshID,
                        .materialAsset   = matID,
                        .mesh            = mesh,
                        .defaultMaterial = mat,
                        .nodeIndex       = 0,
                        .boundingRadius  = 1.0f,
                        .localMin        = {-0.5f, -0.5f, -0.5f},
                        .localMax        = {0.5f, 0.5f, 0.5f},
                    }}};
                    return assets->RegisterPrefab(
                        COM::InChain(
                            COM::PrefabRegistrationInfo {
                                .virtualPath         = virtualPath,
                                .emissiveFactorScale = 1.0f,
                                .nodes               = COM::Span<const COM::PrefabNodeInfo>(nodes.data(), nodes.size()),
                                .parts               = COM::Span<const COM::PrefabPartInfo>(parts.data(), parts.size()),
                            }
                        )
                    );
                }

                void UnloadTextures(COM::IGraphicsDevice*) noexcept override {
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
            if (inst.has_value() && ExpectTrue(!inst->entities.empty())) {
                const auto* name = engine->Entities()->Get<Components::NameComponent>(inst->entities[0]);
                ExpectTrue(name != nullptr && std::string_view(name->name) == "autoloaded_prop");
            }

            ExpectTrue(host.Unregister(importer.Get()));
            return {};
        }
    };
};
} // namespace
