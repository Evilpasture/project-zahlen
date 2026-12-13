// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

// Minimal COM host for inspecting glTF / GLB assets. Drop a .glb / .gltf file
// onto the window (or pass --model <path>) to upload, animate, and orbit it.

#include <Animation/Context.hpp>
#include <print>
#include <cstdio>
#include <Animation/AnimationSystem.hpp>
#include <Animation/Animator.hpp>
#include <Camera/TargetCamera.hpp>
#include <CommandLine/CommandLine.hpp>
#include <Signal/CrashHandler.hpp>
#include <Assets/AssetLibrary.hpp>
#include <Assets/AssetServices.hpp>
#include <Assets/SceneResourceCache.hpp>
#include <Zahlen/COM/EngineFactory.hpp>
#include <Zahlen/COM/IActionContext.hpp>
#include <Zahlen/COM/IAssetLibrary.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IWindowHost.hpp>
#include <Zahlen/COM/IServiceRegistry.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <App/ConfigCli.hpp>
#include <Zahlen/Core/Platform.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/COM/ISceneResourceCache.hpp>
#include <Zahlen/Physics/PhysicsValues.hpp>
#include <Zahlen/Render/ResourceScope.hpp>
#include "PrimitiveEntity.hpp"
#include <Zahlen/Engine/Clock.hpp>
#include <FileSystem/Paths.hpp>
#include <UI/GUI.hpp>
#include <UI/HostUI.hpp>
#include <App/HostAssets.hpp>
#include <Zahlen/Log.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/Math/Vec4.hpp>
#include <Zahlen/Threading/TaskSystem.hpp>
#include <Zahlen/COM/ILogger.hpp>
#include <glTF/GLTFAssets.hpp>
#include <glTF/GLTFDocument.hpp>

#if defined(ZHLN_HAS_FONTS)
#include <Fonts/Fonts.hpp>
#endif

#include <algorithm>
#include <array>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {

struct InspectorState {
    ZHLN::IEngine*           engine = nullptr;
    // The host's provider: this sample opens dropped files through it and
    // mounts their directory on it. It is not the engine's.
    ZHLN::IAssetFileProvider* files = nullptr;
    ZHLN::Animation::Context animCtx {};
    std::optional<ZHLN::GLTF::Document> document;
    ZHLN::GLTF::Asset             asset {};
    std::vector<ZHLN::Entity>     spawned;
    ZHLN::Entity                  orbitPivot {};
    std::string                   pendingDrop;
    std::string                   mountedHostDir;
    std::string                   status = "Drop a .glb / .gltf file onto the window";
    uint64_t                      lastGeneration = 0;

    void ClearModel() {
        if (engine == nullptr) return;
        auto& ents = *engine->Entities();
        for (ZHLN::Entity e : spawned) {
            if (ents.IsAlive(e)) ents.Despawn(e);
        }
        spawned.clear();
        if (asset.ownsResources) {
            for (ZHLN::TextureID tex : asset.textures) {
                if (tex != ZHLN::TextureID {}) engine->Graphics()->UnloadTexture(tex);
            }
        }
        asset = {};
        document.reset();
    }

    void LoadPath(std::string_view path) {
        if (engine == nullptr || files == nullptr) return;
        std::string virtualPath = std::string(path);
        if (!files->VirtualFileExists(std::string_view(virtualPath))) {
            std::filesystem::path hostPath(path);
            if (!std::filesystem::exists(hostPath)) {
                if (const auto found = ZHLN::FS::Paths::FindDataFile("resources/assets/" + std::string(path))) {
                    hostPath = *found;
                }
            }
            if (std::filesystem::exists(hostPath)) {
                if (!mountedHostDir.empty()) {
                    (void)files->UnmountDirectory(std::string_view(mountedHostDir));
                    mountedHostDir.clear();
                }
                const std::filesystem::path dir = hostPath.has_parent_path() ? hostPath.parent_path() : std::filesystem::current_path();
                mountedHostDir                  = dir.string();
                (void)files->MountDirectory(std::string_view(mountedHostDir), "inspector", false);
                virtualPath = "inspector/" + hostPath.filename().string();
            }
        }
        auto doc = ZHLN::GLTF::Read(*files, virtualPath);
        if (!doc) {
            status = "Failed to decode: " + std::string(path);
            ZHLN::Log<ZHLN::LogSeverity::Error>("{}: {}", status, doc.error());
            return;
        }
        for (const auto& warning : doc->warnings)
            ZHLN::Log<ZHLN::LogSeverity::Warning>("glTF: {}", warning);
        auto uploaded = ZHLN::GLTF::Upload(*engine->Services()->Query<ZHLN::IAssetLibrary>(), *engine->Graphics(), engine->Simulation(), *doc);
        if (!uploaded) {
            status = "Failed to upload: " + std::string(path);
            ZHLN::Log<ZHLN::LogSeverity::Error>("{}: {}", status, uploaded.error());
            return;
        }
        ClearModel();
        const bool animated = !doc->animations.empty();
        spawned = engine->Services()->Query<ZHLN::IAssetLibrary>()->Instantiate(
            uploaded->hash,
            animated ? ZHLN::PrefabSpawnFlags::Animate : ZHLN::PrefabSpawnFlags::None
        );
        if (spawned.empty()) {
            status = "Failed to instantiate: " + std::string(path);
            return;
        }
        if (animated && !spawned.empty()) {
            engine->Entities()->Attach(spawned.front(), ZHLN::Animation::AnimatorComponent {.prefabAsset = ZHLN::AssetID {uploaded->hash}, .currentTrackIdx = 0, .currentLoop = true});
        }

        ZHLN::FVec3 bmin {-1.0f, -1.0f, -1.0f};
        ZHLN::FVec3 bmax {1.0f, 1.0f, 1.0f};
        if (const auto b = engine->Services()->Query<ZHLN::IAssetLibrary>()->GetPrefabBounds(uploaded->hash); b.HasValue() && b.Value().hasParts) { bmin = b.Value().min; bmax = b.Value().max; }
        const ZHLN::FVec3 center = (bmin + bmax) * 0.5f;
        const float radius = std::max((bmax - bmin).Length() * 0.5f, 0.5f);

        auto& ents = *engine->Entities();
        if (orbitPivot == ZHLN::Entity {} || !ents.IsAlive(orbitPivot)) {
            orbitPivot = ents.Spawn(ZHLN::Components::TransformComponent {.position = center});
        } else {
            ents.Patch<ZHLN::Components::TransformComponent>(orbitPivot, [&](auto& t) { t.position = center; });
        }
        const ZHLN::Entity cam = ents.UniqueEntity<ZHLN::Components::MainCameraTagComponent>();
        if (cam != ZHLN::Entity {}) {
            ZHLN::CameraRig::TargetComponent rig {};
            rig.target         = orbitPivot;
            rig.targetOffset   = ZHLN::FVec3::Zero();
            rig.distance       = std::max(radius * 2.4f, 1.5f);
            rig.targetDistance = rig.distance;
            ents.Attach(cam, rig);
        }

        document       = std::move(*doc);
        asset          = std::move(*uploaded);
        lastGeneration = engine->Graphics()->DeviceGeneration();
        status         = std::string(path);
        ZHLN::Log(engine->Logger(), "Loaded '{}' ({} entity/ies).", path, spawned.size());
    }
};

void OnFileDrop(void* userdata, ZHLN::WindowID, ZHLN::COM::Span<const ZHLN::FileDropView> drops) {
    if (userdata == nullptr || drops.empty()) return;
    auto& state = *static_cast<InspectorState*>(userdata);
    const auto p = std::string_view(drops[0].sourcePath);
    if (!p.empty()) state.pendingDrop = std::string(p);
}

} // namespace

auto main(int argc, char* argv[]) -> int {
    ZHLN::Platform::Init();
    ZHLN::EngineConfig engineConfig {
        .physics = {.maxBodies = 2048, .maxBodyPairs = 4096, .maxContactConstraints = 4096},
        .appName = "Zahlen :: glTF Inspector",
    };
    std::string initialModel;
    const std::array extraFlags {
        ZHLN::CliFlag {
            .key         = "--model",
            .placeholder = "<path>",
            .description = "Initial .glb / .gltf asset to open",
            .action      = [&](std::string_view v) -> std::expected<void, ZHLN::CommandLineError> {
                if (v.empty()) return std::unexpected(ZHLN::CommandLineError::MissingValue);
                initialModel.assign(v);
                return {};
            },
        },
    };

    auto optionsRes = ZHLN::ParseEngineConfig(std::span(argv, static_cast<size_t>(argc)), engineConfig, extraFlags);
    if (!optionsRes) {
        std::println(stderr, "[Sample] command line: {}", optionsRes.error());
        return EXIT_FAILURE;
    }
    if (optionsRes->helpRequested || optionsRes->versionRequested || optionsRes->graphRequested) {
        return EXIT_SUCCESS;
    }

    static ZHLN::CrashState crashState;
    ZHLN::SetupSignalHandler(crashState);
    ZHLN::TaskSystem::Scope taskScope;

    auto engineRes = ZHLN::CreateEngine(engineConfig);
    if (!engineRes) {
        std::println(stderr, "Failed to initialize Engine: {}", engineRes.error());
        return EXIT_FAILURE;
    }
    auto engine = std::move(*engineRes);

    // Raw-engine host: install the asset services explicitly and own them
    // for the process lifetime (App does this automatically for App hosts).
    auto assetServices = ZHLN::Assets::InstallAssetServices(*engine);
    if (!assetServices) {
        std::println(stderr, "Failed to install asset services.");
        return EXIT_FAILURE;
    }

    // The host owns the mounts and the formats. The engine caches what an
    // importer registers and never sees a path -- there is nothing to hand it.
    auto hostAssets = ZHLN::Host::HostAssets::Create();
    if (!hostAssets) {
        std::println(stderr, "Failed to create the host asset context.");
        return EXIT_FAILURE;
    }

    const ZHLN::WindowID primary = engine->WindowHost()->PrimaryWindow();
    if (!engineConfig.headless) {
        engine->WindowHost()->FocusWindow(primary);
    }

    ZHLN::HostUI hostUI(*engine);
#if defined(ZHLN_HAS_FONTS)
    if (!hostAssets->VirtualFileExists(ZHLN::Fonts::kVendoredFontVirtualPath)) {
        if (const auto found = ZHLN::FS::Paths::FindDataFile(ZHLN::Fonts::kVendoredFontDataRelPath)) {
            const std::string fontsDir = found->parent_path().parent_path().string();
            (void)hostAssets->MountDirectory(std::string_view(fontsDir), "fonts", false);
        }
    }
    if (auto fontAsset = ZHLN::Fonts::LoadBakedFont(*hostAssets, ZHLN::Fonts::VendoredDefaultFontSource()); !fontAsset) {
        ZHLN::Log<ZHLN::LogSeverity::Warning>("Font asset failed to load ({}), using embedded default.", fontAsset.error());
    } else {
        hostUI.SetBakedFont(std::move(*fontAsset));
    }
#endif

    // Default studio sun + floor so any dropped model reads immediately.

    auto cacheRef = engine->Services()->Query<ZHLN::ISceneResourceCache>();
    auto* cache = cacheRef.Get();
    (void)ZHLN::Samples::ComposePrimitive(
        *engine, cache, ZHLN::PrimitiveRecipe::Plane(24.0f), {},
        ZHLN::MaterialConfig::Basic(ZHLN::FVec4 {0.22f, 0.24f, 0.28f, 1.0f}));
    engine->Entities()->Spawn(
        ZHLN::Components::SunTagComponent {},
        ZHLN::Components::LightComponent {
            .type        = ZHLN::LightType::Sun,
            .color       = ZHLN::FVec3{1.0f, 0.97f, 0.92f},
            .intensity   = 18.0f,
            .direction   = ZHLN::FVec3{0.40f, 1.0f, 0.35f}.Normalized(),
            .castsShadow = true,
        }
    );

    InspectorState state {
        .engine         = engine.Get(),
        .files          = hostAssets->Files(),
        .lastGeneration = engine->Graphics()->DeviceGeneration(),
    };
    engine->WindowHost()->SetFileDropCallback(primary, &OnFileDrop, &state);
    if (!initialModel.empty()) {
        state.LoadPath(initialModel);
    }

    ZHLN::CameraRig::Layer cameraRigLayer {};
    if (const auto started = cameraRigLayer.Start(*engine); !started.HasValue()) {
        ZHLN::Log<ZHLN::LogSeverity::Error>("Failed to register camera rig system.");
        return EXIT_FAILURE;
    }
    ZHLN::Clock clock({.maxDeltaTime = 0.05f});
    while (engine->IsRunning()) {
        const float dt = clock.Tick();
        ZHLN::CheckForCrashes(crashState, engine.Get());
        engine->ProcessEvents();

        if (engine->Actions()->KeyPressed(ZHLN::KeyCode::Escape, ZHLN::kPrimarySeat)) {
            engine->RequestClose();
            break;
        }
        if (!state.pendingDrop.empty()) {
            const std::string dropped = std::move(state.pendingDrop);
            state.pendingDrop.clear();
            state.LoadPath(dropped);
        }
        if (state.document && engine->Graphics()->DeviceGeneration() != state.lastGeneration) {
            if (ZHLN::GLTF::RebuildGPUResources(*engine, *state.document, state.asset)) {
                state.lastGeneration = engine->Graphics()->DeviceGeneration();
            }
        }

        ZHLN::Animation::Step(*engine, state.animCtx, dt);

        if (!engineConfig.headless) {
            const ZHLN::Extent2D extent = engine->WindowHost()->WindowExtent(primary);
            if (extent.width > 0 && extent.height > 0) {
                hostUI.BeginFrame();
                const auto uiInput = hostUI.ConsumeInput(dt, primary);
                auto frame = hostUI.Context().BeginFrame(uiInput);
                frame.Text(state.status, 15.0f, {0.92f, 0.94f, 0.98f, 1.0f});
                hostUI.Submit(std::move(frame).End(), primary);
            }
        }

        cameraRigLayer.BeforeRender(*engine, dt);
        const auto result = engine->Tick(dt);
        if (!result.HasValue()) {
            ZHLN::Log<ZHLN::LogSeverity::Error>("frame failed: {}", result.Error());
            cameraRigLayer.Stop(*engine);
            state.ClearModel();
            return EXIT_FAILURE;
        }
    }

    cameraRigLayer.Stop(*engine);
    engine->WindowHost()->SetFileDropCallback(primary, nullptr, nullptr);
    state.ClearModel();
    return EXIT_SUCCESS;
}
