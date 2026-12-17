// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "SampleAssets.hpp"
#include "SampleRig.hpp"
#include <Animation/Components.hpp>
#include <Animation/PrefabRig.hpp>
#include <Animation/ProceduralMath.hpp>
#include <App/App.hpp>
#include <BSP/BSPAssets.hpp>
#include <BSP/BSPGeometry.hpp>
#include <BSP/BSPLighting.hpp>
#include <BSP/BSPRead.hpp>
#include <BSP/BSPScene.hpp>
#include <BSP/SourceAsset.hpp>
#include <BSP/SourceVFS.hpp>
#include <BSP/StudioModelAssets.hpp>
#include <Benchmark/Viewer/BenchmarkViewer.hpp>
#include <Camera/TargetCamera.hpp>
#include <CharacterController/CharacterComponents.hpp>
#include <CharacterController/CharacterController.hpp>
#include <CommandLine/CommandLine.hpp>
#include <FileSystem/Paths.hpp>
#include <FreeCam/FreeCam.hpp>
#include <Interaction/BSPInteraction.hpp>
#include <Interaction/InteractionComponents.hpp>
#include <Interaction/InteractionSystem.hpp>
#include <Scene/Scene.hpp>
#include <UI/GUI.hpp>
#include <UI/HostUI.hpp>
#include <Zahlen/COM/IActionContext.hpp>
#include <Zahlen/COM/IAssetFileProvider.hpp>
#include <Zahlen/COM/IAssetImporters.hpp>
#include <Zahlen/COM/IAssetLibrary.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/COM/ILogger.hpp>
#include <Zahlen/COM/IServiceRegistry.hpp>
#include <Zahlen/COM/ISimulation.hpp>
#include <Zahlen/COM/IWindowHost.hpp>
#include <Zahlen/Core/Description.hpp>
#include <Zahlen/Core/Hash.hpp>
#include <Zahlen/Core/String.hpp>
#include <Zahlen/ECS/Entity.hpp>
#include <Zahlen/ECS/Systems.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/Input/ActionValues.hpp>
#include <Zahlen/Input/Input.hpp>
#include <Zahlen/Log.hpp>
#include <Zahlen/Math/Angles.hpp>
#include <Zahlen/Math/Camera.hpp>
#include <Zahlen/Math/Geometry2D.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include <Zahlen/Math/Quat.hpp>
#include <Zahlen/Math/Transform.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/Math/Vec4.hpp>
#include <Zahlen/Physics/PhysicsValues.hpp>
#include <Zahlen/Render/GraphicsSettings.hpp>
#include <Zahlen/Render/Types.hpp>
#include <glTF/GLTFAssets.hpp>
#include <glTF/GLTFDocument.hpp>

#include <cstdio>
#include <expected>
#include <format>
#include <memory>
#include <print>

#if defined(ZHLN_HAS_FONTS)
#include <Fonts/Fonts.hpp>
#endif

import ZHLN.Locomotion;
import ZHLN.ProceduralAnimation;

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>
#include <Zahlen/COM/LoggerView.hpp>

namespace {

using ZHLN::FVec3;
using ZHLN::FVec4;

inline constexpr std::string_view kDefaultMapPath   = "import/engine_assets/maps/gm_murder_drones.bsp";
inline constexpr std::string_view kDefaultAssetRoot = "import/engine_assets";

// The procedural character's rig. GLTF::LoadGLBPrefab resolves its argument
// under resources/assets/ relative to the working directory, so these are asset
// names, not paths -- exactly the strings ProceduralAnimationSample's
// ZHLN_PROCEDURAL_RIG takes. UziProc.glb is tracked with Git LFS and an
// unpulled checkout sees a 133-byte pointer file, so the sample falls back to
// the committed reference rig and finally to the in-memory procedural one.
inline constexpr std::string_view kDefaultRigPath  = "UziProc.glb";
inline constexpr std::string_view kFallbackRigPath = "ProceduralAnimationBaseRig.glb";

[[nodiscard]] auto ReadFileBytes(const std::filesystem::path& path) -> std::optional<std::vector<std::byte>> {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) {
        return std::nullopt;
    }
    const std::streamsize size = file.tellg();
    if (size <= 0) {
        return std::nullopt;
    }
    file.seekg(0);
    std::vector<std::byte> out(static_cast<size_t>(size));
    if (!file.read(reinterpret_cast<char*>(out.data()), size)) {
        return std::nullopt;
    }
    return out;
}

// --- Captured mouse, crosshair, crosshair pick ----------------------------------

// Screen-centre reticle geometry, in pixels. The GUI has no line primitive --
// a Box is a filled rounded quad -- so the reticle is five of those: four arms
// with a hole in the middle and a dot in the hole. Zero texture, zero font, and
// it survives a build with no font domain at all, which a text HUD would not.
inline constexpr float kCrosshairArm       = 7.0f;   // px, centre to tip
inline constexpr float kCrosshairThickness = 2.0f;   // px
inline constexpr float kCrosshairGap       = 3.0f;   // px, hole radius
inline constexpr float kCrosshairDot       = 2.0f;   // px, centre dot
inline constexpr float kPickDistance       = 400.0f; // m, ray length

// What the crosshair is over, refreshed once per frame after the camera has
// been posed. Screen centre is where the camera looks, so this ray is exactly
// what the eye is pointed at.
struct CrosshairPick {
    bool         hasHit    = false;
    std::string  label     = "world brush"; // entity name, or BSP world geometry
    FVec3        position  = FVec3::Zero();
    FVec3        normal    = FVec3::UnitY();
    float        distance  = 0.0f;
    uint32_t     bodyIndex = 0;
    ZHLN::Entity entity {};
};

// A readable label for whatever the crosshair is over. Prefers the Source
// classname/targetname the interaction layer dispatches on, then the ECS name,
// then the raw entity id -- the same ladder InteractionSystem's own debug aid
// uses, so a name here means the same thing it means there.
[[nodiscard]] auto PickLabel(ZHLN::IEntities& reg, ZHLN::Entity e) -> std::string {
    if (const auto meta = reg.Get<ZHLN::Interaction::BSPEntityMetadataComponent>(e)) {
        if (!meta->className.empty()) {
            return std::string(meta->className.c_str()) + (meta->targetName.empty() ? std::string {} : (" '" + std::string(meta->targetName.c_str()) + "'"));
        }
    }
    if (const auto name = reg.Get<ZHLN::Components::NameComponent>(e); name && !name->name.empty()) {
        return std::string(name->name.c_str());
    }
    return "entity#" + std::to_string(e.index);
}

// --- First-person rig -----------------------------------------------------------

// Source-style player proportions in metres. The hull itself is no longer
// authored here: it is fitted to the imported rig (see kDefaultRigPath), which
// is also what puts the body's model origin at the character's feet -- the
// contract ZHLN.ProceduralAnimation evaluates against. The eye height below is
// only the fallback used until the procedural first-person layer publishes an
// evaluated eye position; the walk and jump tuning stay this sample's own.
inline constexpr float kEyeHeightMeters = 1.62f; // used when the rig has no head
inline constexpr float kWalkSpeedMeters = 5.0f;  // GMod walk is 200 u/s = 5.08 m/s
inline constexpr float kJumpForceMeters = 6.0f;  // against the integrator's fixed 32 m/s^2 gravity
inline constexpr float kLookSensitivity = 0.12f;
// Cruise speed for the fly camera the V toggle hands the view to
// (extensions/FreeCam). Walking is 5 m/s, so this is a map-tour pace, and the
// extension's own sprint multiplier still applies on Left Shift.
inline constexpr float kFlySpeedMeters = 8.0f;

// --- Procedural character -------------------------------------------------------

// Ported from ProceduralAnimationSample: the same rig attach, the same layer
// switches and the same first-person hand-off. The model-space contract is that
// sample's -- +Y up, +Z character forward, one unit is one metre -- so the same
// evaluator drives resources/assets/UziProc.glb here.

// Third-person orbit rig the T toggle installs (extensions/Camera). Distances
// are metres; the framing mirrors SpawnCharacter's in ZHLN.Locomotion.
inline constexpr float kOrbitDistance  = 4.50f;
inline constexpr float kOrbitPitch     = -12.0f;
inline constexpr float kOrbitStiffness = 15.0f;
inline constexpr float kOrbitFov       = 52.0f;

// How far along the view axis the autonomous look-at target sits. The head
// tracks where the player is looking instead of a fixed point.
inline constexpr float kLookAtDistance = 8.0f;

// Camera-relative turning. The controller only faces the character along its
// travel direction, so a Source player stands still and looks around while the
// model keeps facing wherever it walked last. Past this angle between the view
// and the body, the character is turned the rest of the way with an exponential
// slew: it holds its ground through small look offsets and catches up in one
// sweep when the view really moves. Only the threshold is authored here --
// CharacterMovement already has its own turnSpeed for travel.
inline constexpr float kBodyFacingThresholdDegrees = 12.0f;
inline constexpr float kBodyFacingSlewSpeed        = 14.0f;

// What the sample owns of the character's view state. The look angles live here
// rather than in Camera.yaw/pitch because the procedural first-person layer
// rewrites both from the evaluated head every frame, while PlayerIntent (later
// in the same frame) has to keep reading the player's own look to turn WASD
// into a world direction.
struct ProceduralViewState {
    bool                                       firstPerson  = true;
    bool                                       lookAtSaved  = false;
    float                                      lookAtWeight = 0.85f;
    float                                      yaw          = 0.0f;
    float                                      pitch        = 0.0f;
    std::vector<ZHLN::Samples::HiddenHeadMesh> headMeshes;
};

void PrintControlsBanner(std::string_view mapPath) {

    std::println(stderr, "==================================================================");
    std::println(stderr, "       Zahlen Engine :: Source World Ingestion Sample             ");
    std::println(stderr, "==================================================================");
    std::println(stderr, "Map: {}", mapPath);
    std::println(stderr, "Controls:");
    std::println(stderr, "  WASD          - Move");
    std::println(stderr, "  Mouse         - Look around (captured; no button to hold)");
    std::println(stderr, "  Space         - Jump");
    std::println(stderr, "  Left Shift    - Sprint");
    std::println(stderr, "  E             - Interact with doors, buttons, and triggers");
    std::println(stderr, "  V             - Toggle free camera (WASD fly, Space/E up, Q down, Left Shift fast)");
    std::println(stderr, "                  The character waits where you left it; V puts the view back on it.");
    std::println(stderr, "  T             - Toggle the procedural third-person orbit rig (hold RMB to orbit; rig and head shown)");
    std::println(stderr, "                  First person keeps the free look and hides the imported head and hair.");
    std::println(stderr, "  F3            - Toggle the logic benchmark panel (extensions/Benchmark; its own world, not this map)");
    std::println(stderr, "  F4            - Toggle the frame telemetry panel (average FPS, 1%/0.1% frame-time lows, GPU stage timings)");
    std::println(stderr, "                  Its Capture button writes one CSV row per frame under build/cache/captures/.");
    std::println(stderr, "  F             - Log what the crosshair is over");
    std::println(stderr, "  M             - Toggle mouse capture (release the cursor to use the window)");
    std::println(stderr, "  Escape        - Quit sample");
    std::println(stderr, "==================================================================");
}

// --- Void-fall diagnostic -----------------------------------------------------

// Props whose physics hull slips through a visible floor fall forever: nothing
// below the map can stop them. To put a name on them, the sample hangs an
// invisible sensor slab a fixed drop below the map bounds. A dynamic prop that
// touches it has fallen into the void; the listener pairs that contact with
// the last surface the prop was in contact with -- the visible plane it
// slipped through -- and queues exactly one log line per prop, so a prop
// grinding on the catcher can never flood stdout.
inline constexpr float kVoidCatcherDropMeters = 15.0f;

struct VoidPropTracker {
    float                                    thresholdY = -1000.0f;
    std::unordered_set<uint32_t>             reported;
    bool                                     armed = false;

    void Arm(const FVec3& boundsMin) {
        thresholdY = boundsMin.y - kVoidCatcherDropMeters;
        reported.clear();
        armed = true;
    }

    void Poll(ZHLN::IEntities& reg, ZHLN::Entity ignoreEntity) {
        if (!armed) return;
        for (const ZHLN::Entity e : reg.EntitiesWith<ZHLN::Components::DynamicBodyComponent>()) {
            if (reported.contains(e.index)) continue;
            const auto phys = reg.Get<ZHLN::Components::DynamicBodyComponent>(e);
            if (!phys || phys->bodyID == ZHLN::Physics::DynamicBodyID {} || e == ignoreEntity) continue;
            const auto tr = reg.Get<ZHLN::Components::TransformComponent>(e);
            if (!tr || tr->position.y > thresholdY) continue;
            reported.insert(e.index);
            std::println(stderr, "VOID FALL: prop '{}' reached the void at ({:.2f}, {:.2f}, {:.2f}).",
                PickLabel(reg, e), tr->position.x, tr->position.y, tr->position.z);
        }
    }
};

struct BspInput {
    static constexpr std::string_view      kActionMap = "bsp_sample";
    static constexpr ZHLN::ActionMapConfig kDefaultMap {.name = kActionMap, .consumePhysicalInputs = false};

    ZHLN::ActionState quit               ZHLN_ANNOTATION(ZHLN::Bind<ZHLN::InputBinding::Key(ZHLN::KeyCode::Escape)> {}) {};
    ZHLN::ActionState toggleFreeCam      ZHLN_ANNOTATION(ZHLN::Bind<ZHLN::InputBinding::Key(ZHLN::KeyCode::V)> {}) {};
    ZHLN::ActionState toggleMouseCapture ZHLN_ANNOTATION(ZHLN::Bind<ZHLN::InputBinding::Key(ZHLN::KeyCode::M)> {}) {};
    ZHLN::ActionState toggleBenchmark    ZHLN_ANNOTATION(ZHLN::Bind<ZHLN::InputBinding::Key(ZHLN::KeyCode::F3)> {}) {};
    ZHLN::ActionState toggleTelemetry    ZHLN_ANNOTATION(ZHLN::Bind<ZHLN::InputBinding::Key(ZHLN::KeyCode::F4)> {}) {};
    ZHLN::ActionState logPick            ZHLN_ANNOTATION(ZHLN::Bind<ZHLN::InputBinding::Key(ZHLN::KeyCode::F)> {}) {};
    ZHLN::ActionState toggleView         ZHLN_ANNOTATION(ZHLN::Bind<ZHLN::InputBinding::Key(ZHLN::KeyCode::T)> {}) {};
};

struct BspConfig {
    bool skybox ZHLN_ANNOTATION(
        ZHLN::Description<"Import the map's 3D skybox (background scenery; default: off)"> {}
    ) = false;
    std::filesystem::path map ZHLN_ANNOTATION(
        ZHLN::Description<"Load a BSP map other than the default gm_murder_drones.bsp"> {}
    ) = kDefaultMapPath;
};

struct BSPSampleLayer {
    const BspConfig&                     config;
    ZHLN::Samples::ProceduralRigConfig   rigConfig {};
    std::optional<ZHLN::BSP::Map>        bspMap;
    std::unique_ptr<ZHLN::GUI::Context>  hudGui;
    std::unique_ptr<ZHLN::HostUI>        hostUI;
    std::unique_ptr<ZHLN::Bench::Viewer> benchmarkViewer;
    std::vector<ZHLN::TextureID>         ownedTextures;
    ZHLN::WindowID                       primary {};

    CrosshairPick             pick {};
    bool                      mouseCaptured    = false;
    bool                      freeCamOwnedLook = false;
    ZHLN::Entity              player {};
    std::vector<ZHLN::Entity> playerRigParts;
    ZHLN::BSP::ImportOptions  rigImportOpts {};
    ProceduralViewState       view {};
    VoidPropTracker           voidTracker {};

    void SetMouseCaptured(ZHLN::IEngine& engine, bool captured) {
        mouseCaptured = captured;
        engine.WindowHost()->CaptureMouse(engine.WindowHost()->PrimaryWindow(), captured);
    }

    // One mesh ray from the eye along the view axis. Runs after Tick because
    // PhysicsContext::Raycast returns empty while the world is stepping.
    void UpdateCrosshairPick(ZHLN::IEngine& engine) {
        pick = CrosshairPick {};

        auto&              reg    = *engine.Entities();
        const ZHLN::Entity camEnt = reg.UniqueEntity<ZHLN::Components::MainCameraTagComponent>();
        if (camEnt == ZHLN::Entity {}) {
            return;
        }
        const auto cc = reg.Get<ZHLN::Components::CameraComponent>(camEnt);
        if (!cc) {
            return;
        }

        const FVec3 dir = cc->Forward();
        if (dir.LengthSquared() < 1e-6f) {
            return;
        }

        const ZHLN::Physics::RaycastResult hit =
            engine.Simulation()->Raycast(cc->position.Cast<double>(), dir, kPickDistance, ZHLN::Physics::BodyID {});
        if (!hit.hasHit) {
            return;
        }

        pick.hasHit    = true;
        pick.position  = hit.position.Cast<float>();
        pick.normal    = hit.normal;
        pick.distance  = hit.fraction * kPickDistance;
        pick.bodyIndex = hit.bodyID.index;

        auto matchRole = [&]<typename CompT>() -> bool {
            for (const ZHLN::Entity e: reg.EntitiesWith<CompT>()) {
                const auto phys = reg.Get<CompT>(e);
                if (!phys || !phys->bodyID.IsValid()) {
                    continue;
                }
                if (phys->bodyID == hit.bodyID) {
                    pick.label  = PickLabel(reg, e);
                    pick.entity = e;
                    return true;
                }
            }
            return false;
        };
        (void) (matchRole.template operator()<ZHLN::Components::StaticBodyComponent>() ||
                matchRole.template operator()<ZHLN::Components::KinematicBodyComponent>() ||
                matchRole.template operator()<ZHLN::Components::DynamicBodyComponent>() ||
                matchRole.template operator()<ZHLN::Components::CharacterBodyComponent>());
    }

    void DrawCrosshairHUD(ZHLN::IEngine& engine, float dt) {
        hudGui->SetFontAtlas(hostUI->GetFontAtlas());
        ZHLN::GUI::Frame ui = hudGui->BeginFrame(hostUI->ConsumeInput(dt));

        const ZHLN::Extent2D viewport = engine.WindowHost()->WindowExtent(engine.WindowHost()->PrimaryWindow());
        const float          cx       = static_cast<float>(viewport.width) * 0.5f;
        const float          cy       = static_cast<float>(viewport.height) * 0.5f;
        const float          half     = kCrosshairThickness * 0.5f;

        const FVec4 armInk {0.82f, 0.92f, 1.00f, 0.85f};
        const FVec4 dotInk {1.00f, 0.78f, 0.28f, 1.00f};

        auto quad = [&ui](std::string_view id, float x, float y, float w, float h, const FVec4& color) -> void {
            ui.BeginBox(
                id, ZHLN::GUI::BoxConfig {
                        .width   = {.fixed = w},
                        .height  = {.fixed = h},
                        .color   = color,
                        .offsetX = x,
                        .offsetY = y,
                    }
            );
            ui.EndBox();
        };

        quad("xhair-left", cx - kCrosshairGap - kCrosshairArm, cy - half, kCrosshairArm, kCrosshairThickness, armInk);
        quad("xhair-right", cx + kCrosshairGap, cy - half, kCrosshairArm, kCrosshairThickness, armInk);
        quad("xhair-top", cx - half, cy - kCrosshairGap - kCrosshairArm, kCrosshairThickness, kCrosshairArm, armInk);
        quad("xhair-bottom", cx - half, cy + kCrosshairGap, kCrosshairThickness, kCrosshairArm, armInk);
        quad("xhair-dot", cx - kCrosshairDot * 0.5f, cy - kCrosshairDot * 0.5f, kCrosshairDot, kCrosshairDot, dotInk);

        std::string_view prompt;
        if (pick.entity != ZHLN::Entity {} && pick.distance <= 2.5f) {
            auto& reg = *engine.Entities();
            if (const auto door = reg.Get<ZHLN::Interaction::DoorComponent>(pick.entity)) {
                if ((door->flags & ZHLN::Interaction::DoorFlags::Locked) != ZHLN::Interaction::DoorFlags::None) {
                    prompt = "Locked";
                } else if (door->state == ZHLN::Interaction::DoorState::Closed || door->state == ZHLN::Interaction::DoorState::Closing) {
                    prompt = "Press E to open";
                } else if ((door->flags & ZHLN::Interaction::DoorFlags::Toggle) != ZHLN::Interaction::DoorFlags::None) {
                    prompt = "Press E to close";
                }
            } else if (const auto button = reg.Get<ZHLN::Interaction::ButtonComponent>(pick.entity)) {
                if ((button->flags & ZHLN::Interaction::ButtonFlags::Locked) != ZHLN::Interaction::ButtonFlags::None) {
                    prompt = "Locked";
                } else if (
                    button->state == ZHLN::Interaction::ButtonState::Off ||
                    (button->flags & ZHLN::Interaction::ButtonFlags::Toggle) != ZHLN::Interaction::ButtonFlags::None
                ) {
                    prompt = "Press E to activate";
                }
            }
        }

        if (!prompt.empty()) {
            ui.Box(
                "interaction-prompt",
                ZHLN::GUI::BoxConfig {
                    .width        = {.fixed = 220.0f},
                    .height       = {.fixed = 34.0f},
                    .color        = {0.02f, 0.03f, 0.05f, 0.82f},
                    .cornerRadius = {5.0f, 5.0f, 5.0f, 5.0f},
                    .padding      = 7.0f,
                    .alignMain    = ZHLN::GUI::Alignment::Center,
                    .alignCross   = ZHLN::GUI::Alignment::Center,
                    .offsetX      = cx - 110.0f,
                    .offsetY      = cy + 28.0f,
                },
                [&]() -> void { ui.Text(prompt, 16.0f, {0.92f, 0.96f, 1.0f, 1.0f}); }
            );
        }

        // The benchmark viewer is ticked once per frame in Tick() so panels and
        // headless runs advance at the same rate without double-ticking here.
        if (benchmarkViewer && (benchmarkViewer->IsVisible() || benchmarkViewer->IsTelemetryVisible())) {
            benchmarkViewer->SetFontAtlas(&hostUI->GetFontAtlas());
            benchmarkViewer->DrawPanels(ui, engine);
        }

        hostUI->Submit(std::move(ui).End());
    }

    // The player's glTF rig is spawned outside the BSP importer, so sample the
    // leaf ambient cube at the player's position and write it onto the parts.
    void UpdatePlayerRigAmbientCube(ZHLN::IEngine& engine) {
        if (!bspMap || player == ZHLN::Entity {} || playerRigParts.empty()) {
            return;
        }
        auto& reg = *engine.Entities();
        if (!reg.IsAlive(player)) {
            return;
        }
        const auto world = reg.Get<ZHLN::Components::WorldTransformComponent>(player);
        if (!world) {
            return;
        }
        const FVec3                e   = world->world.Column(3).XYZ();
        const float                s   = rigImportOpts.unitScale;
        const std::array<float, 3> src = {e.x / s, -e.z / s, e.y / s};

        const auto cubeOpt = ZHLN::BSP::SampleLeafAmbientCube(*bspMap, src);
        if (!cubeOpt) {
            return;
        }
        std::array<ZHLN::FVec4, 6> engineCube {};
        for (size_t f = 0; f < 6; ++f) {
            const float k = rigImportOpts.propAmbientCubeScale;
            engineCube[f] = {(*cubeOpt)[f][0] * k, (*cubeOpt)[f][1] * k, (*cubeOpt)[f][2] * k, 1.0f};
        }
        for (const ZHLN::Entity part: playerRigParts) {
            if (!reg.IsAlive(part)) {
                continue;
            }
            if (!reg.Patch<ZHLN::Components::AmbientCubeComponent>(part, [&](auto& c) { c.cube = engineCube; })) {
                reg.AttachMany(part, ZHLN::Components::AmbientCubeComponent {.cube = engineCube});
            }
        }
    }

    void AttachCharacterRig(
        ZHLN::IEngine&                                   engine,
        std::string_view                                 glbPath,
        const std::optional<ZHLN::GLTF::Document>&       prefab,
        const std::optional<ZHLN::Animation::PrefabRig>& rigInfo,
        uint64_t                                         prefabHash,
        float                                            characterHeight
    ) {
        auto& reg = *engine.Entities();

        ZHLN::ProceduralLocomotionComponent locomotion {
            .strideLength = 1.40f,
            .stepHeight   = 0.22f,
            .legReach     = 0.83f,
        };
        ZHLN::HairStrandsComponent      hair {};
        ZHLN::ProceduralLookAtComponent lookAt {
            .targetWorldPos = FVec3(0.0f, 2.0f, 4.0f),
            .weight         = 0.85f,
            .maxAngleDeg    = 70.0f,
        };
        const bool useBicubic = rigConfig.poseInterpolation == ZHLN::Samples::RigPoseInterpolation::Bicubic;
        ZHLN::ProceduralAnimationConfigComponent animationConfig {
            .poseInterpolation       = useBicubic ? ZHLN::PoseInterpolationMode::Bicubic : ZHLN::PoseInterpolationMode::SpringDamper,
            .springStiffness         = rigConfig.springStiffness,
            .springDampingFactor     = rigConfig.springDampingFactor,
            .bicubicTension          = rigConfig.bicubicTension,
            .legIKWeight             = rigConfig.legIKWeight,
            .pelvisDropWeight        = rigConfig.pelvisDropWeight,
            .maxFootHeightCorrection = rigConfig.maxFootHeightCorrection,
            .maxLegExtension         = rigConfig.maxLegExtension,
            .maxIKBodyTiltDegrees    = rigConfig.maxIKBodyTiltDegrees,
            .maxAnkleSidewaysDegrees = rigConfig.maxAnkleSidewaysDegrees,
            .maxAnkleForwardDegrees  = rigConfig.maxAnkleForwardDegrees,
            .enableGait              = rigConfig.enableGait,
            .enableGravityBounce     = rigConfig.enableGravityBounce,
            .enableLegIK             = rigConfig.enableLegIK,
            .worldLockFeet           = rigConfig.worldLockFeet,
            .enableAccelerationTilt  = rigConfig.enableAccelerationTilt,
            .enableUpperBody         = rigConfig.enableUpperBody,
            .enableSecondaryMotion   = rigConfig.enableSecondaryMotion,
            .enforceFootAttachments  = false,
            .authoredPoseOnly        = rigConfig.authoredPoseOnly,
        };

        ZHLN::FirstPersonVisibilityComponent firstPerson {};
        firstPerson.eyeOffsetModel =
            FVec3(0.0f, std::clamp(characterHeight * 0.045f, 0.04f, 0.11f), std::clamp(characterHeight * 0.040f, 0.04f, 0.10f));
        firstPerson.fov       = 75.0f;
        firstPerson.nearPlane = 0.03f;
        firstPerson.enabled   = view.firstPerson;
        firstPerson.hideHead  = true;
        firstPerson.hideHair  = true;

        ZHLN::Log(
            engine.Logger(), "Pose interpolation: {} (stiffness={}, damping factor={}, bicubic tension={}).",
            useBicubic ? "bicubic" : "spring-damper", animationConfig.springStiffness, animationConfig.springDampingFactor,
            animationConfig.bicubicTension
        );
        ZHLN::Log(
            engine.Logger(), "Procedural layers: gait={}, gravity bounce={}, leg IK={}, acceleration tilt={}, upper body={}, secondary motion={}.",
            animationConfig.enableGait, animationConfig.enableGravityBounce, animationConfig.enableLegIK, animationConfig.enableAccelerationTilt,
            animationConfig.enableUpperBody, animationConfig.enableSecondaryMotion
        );
        ZHLN::Log(
            engine.Logger(), "Leg IK weight={}; authored X/Z=true; world lock={}; max height correction={}; pelvis-drop weight={}.",
            animationConfig.enableLegIK ? animationConfig.legIKWeight : 0.0f, animationConfig.worldLockFeet,
            animationConfig.maxFootHeightCorrection, animationConfig.pelvisDropWeight
        );
        ZHLN::Log(
            engine.Logger(), "IK limits: extension={}, body tilt={} deg, ankle sideways={} deg, ankle forward={} deg.",
            animationConfig.maxLegExtension, animationConfig.maxIKBodyTiltDegrees, animationConfig.maxAnkleSidewaysDegrees,
            animationConfig.maxAnkleForwardDegrees
        );
        if (animationConfig.authoredPoseOnly) {
            ZHLN::Log(engine.Logger(), "Authored-pose-only isolation enabled; all procedural layers are bypassed.");
        } else if (!animationConfig.enableLegIK) {
            ZHLN::Log(engine.Logger(), "Leg IK disabled; gait/keyframe layers remain active.");
        }

        if (prefab) {
            ZHLN::Log(engine.Logger(), "GLB model '{}' loaded successfully. Instantiating visual parts...", glbPath);

            int32_t idleTrack = rigInfo ? ZHLN::FindAnimationTrack(*rigInfo, "idle") : -1;
            if (idleTrack < 0 && !prefab->animations.empty()) {
                idleTrack = 0;
            }
            const int32_t walkTrack = rigInfo ? ZHLN::FindAnimationTrack(*rigInfo, "walk") : -1;
            const int32_t runTrack  = rigInfo ? ZHLN::FindAnimationTrack(*rigInfo, "run") : -1;
            if (idleTrack >= 0) {
                const auto& clip = prefab->animations[static_cast<size_t>(idleTrack)];
                ZHLN::Log(
                    engine.Logger(), "Selected idle track {}: '{}' (duration={}, channels={}).", idleTrack, std::string_view(clip.name),
                    clip.duration, clip.channels.size()
                );
                ZHLN::Log(engine.Logger(), "Locomotion tracks: idle={}, walk={}, run={}.", idleTrack, walkTrack, runTrack);
            } else {
                ZHLN::LoggerView {engine.Logger()}.Warn("'{}' contains no authored animation track; bind pose will be shown.", glbPath);
            }

            const std::vector<ZHLN::Entity> parts =
                engine.Services()->Query<ZHLN::IAssetLibrary>()->Instantiate(prefabHash, ZHLN::PrefabSpawnFlags::Animate);
            const auto writtenCount = static_cast<uint32_t>(parts.size());

            for (uint32_t i = 1; i < writtenCount; ++i) {
                reg.Patch<ZHLN::Components::HierarchyComponent>(parts[i], [&](auto& hier) -> auto { hier.parent = player; });
            }
            if (writtenCount > 1) {
                ZHLN::Samples::CollectFirstPersonHeadMeshes(
                    reg, *prefab, std::span<const ZHLN::Entity>(parts.data() + 1, writtenCount - 1), view.headMeshes
                );
                playerRigParts.assign(parts.begin() + 1, parts.begin() + writtenCount);
            }
            if (writtenCount > 0) {
                reg.Despawn(parts[0]);
            }

            reg.AttachMany(
                player,
                ZHLN::Animation::AnimatorComponent {
                    .prefabAsset     = prefabHash,
                    .currentTrackIdx = idleTrack,
                    .currentLoop     = true,
                },
                ZHLN::ProceduralLocomotionTracksComponent {
                    .idleTrack = idleTrack,
                    .walkTrack = walkTrack,
                    .runTrack  = runTrack,
                },
                ZHLN::RigBoneMap {},
                std::move(locomotion), std::move(hair), std::move(lookAt), animationConfig, std::move(firstPerson)
            );
        } else {
            ZHLN::LoggerView {engine.Logger()}.Warn("'{}' not found; falling back to the in-memory procedural rig.", glbPath);

            ZHLN::RigBoneMap proceduralRig {};
            ZHLN::BuildStandardProceduralRig(proceduralRig);

            reg.AttachMany(
                player, std::move(proceduralRig), std::move(locomotion), std::move(hair), std::move(lookAt),
                animationConfig, std::move(firstPerson)
            );
        }
    }

    void SetFirstPersonView(ZHLN::IEngine& engine, bool enabled) {
        auto& entities = *engine.Entities();
        if (player == ZHLN::Entity {} || !entities.IsAlive(player)) {
            return;
        }
        entities.Patch<ZHLN::FirstPersonVisibilityComponent>(player, [enabled](auto& firstPerson) -> auto {
            firstPerson.enabled           = enabled;
            firstPerson.cameraInitialized = false;
        });
        ZHLN::Samples::SetHeadMeshesHidden(entities, view.headMeshes, enabled);
    }

    void ApplyProceduralView(ZHLN::IEngine& engine, bool firstPerson) {
        auto& registry = *engine.Entities();
        if (player == ZHLN::Entity {} || !registry.IsAlive(player)) {
            return;
        }
        const ZHLN::Entity camEnt = registry.UniqueEntity<ZHLN::Components::MainCameraTagComponent>();
        if (camEnt == ZHLN::Entity {}) {
            return;
        }

        if (firstPerson) {
            registry.Detach<ZHLN::CameraRig::TargetComponent>(camEnt);
        } else {
            const auto                             camera    = registry.Get<ZHLN::Components::CameraComponent>(camEnt);
            const ZHLN::DegF                       seedYaw   = camera ? camera->yaw : ZHLN::DegF {view.yaw};
            const ZHLN::DegF                       seedPitch = camera ? camera->pitch : ZHLN::DegF {kOrbitPitch};
            const ZHLN::CameraRig::TargetComponent orbit {
                .target         = player,
                .distance       = kOrbitDistance,
                .targetDistance = kOrbitDistance,
                .yaw            = seedYaw,
                .pitch          = seedPitch,
                .targetOffset   = FVec3(0.0f, 1.30f, 0.0f),
                .stiffness      = kOrbitStiffness,
                .fov            = ZHLN::DegF {kOrbitFov},
                .targetFov      = ZHLN::DegF {kOrbitFov},
            };
            if (!registry.Patch<ZHLN::CameraRig::TargetComponent>(camEnt, [&](auto& rig) -> auto { rig = orbit; })) {
                registry.Attach(camEnt, orbit);
            }
        }

        registry.Patch<ZHLN::FirstPersonVisibilityComponent>(player, [firstPerson](auto& visibility) -> auto {
            visibility.enabled  = firstPerson;
            visibility.hideHead = true;
            visibility.hideHair = true;
        });
        SetFirstPersonView(engine, firstPerson);
        if (firstPerson) {
            registry.Patch<ZHLN::ProceduralLookAtComponent>(player, [this](auto& lookAt) {
                view.lookAtWeight = lookAt.weight;
                view.lookAtSaved  = true;
                lookAt.weight     = 0.0f;
            });
        } else if (view.lookAtSaved) {
            registry.Patch<ZHLN::ProceduralLookAtComponent>(player, [this](auto& lookAt) {
                lookAt.weight = view.lookAtWeight;
            });
            view.lookAtSaved = false;
        }

        view.firstPerson = firstPerson;
        ZHLN::Log(
            engine.Logger(), "Character view: {}.",
            firstPerson ? "FIRST PERSON / FREE LOOK, HEAD HIDDEN"
                        : "THIRD PERSON / PROCEDURAL ORBIT (hold RMB to orbit, T returns to the eye)"
        );
    }

    void SyncViewLookFromCamera(ZHLN::IEntities& registry, ZHLN::Entity camEnt) {
        if (const auto camera = registry.Get<ZHLN::Components::CameraComponent>(camEnt); camera) {
            view.yaw   = camera->yaw.value;
            view.pitch = std::clamp(camera->pitch.value, -89.0f, 89.0f);
        }
        freeCamOwnedLook = false;
    }

    void FirstPersonCameraStep(ZHLN::IEngine& engine, float dt) {
        if (player == ZHLN::Entity {}) {
            return;
        }
        auto& reg = *engine.Entities();
        if (!reg.IsAlive(player)) {
            player = ZHLN::Entity {};
            return;
        }
        const ZHLN::Entity camEnt = reg.UniqueEntity<ZHLN::Components::MainCameraTagComponent>();
        if (camEnt == ZHLN::Entity {}) {
            return;
        }

        const auto orbitCamera = reg.Get<ZHLN::CameraRig::TargetComponent>(camEnt);
        if (reg.Get<ZHLN::FreeCam::TagComponent>(camEnt) || (orbitCamera && reg.IsAlive(orbitCamera->target))) {
            return;
        }

        if (freeCamOwnedLook) {
            SyncViewLookFromCamera(reg, camEnt);
        }

        const auto trans = reg.Get<ZHLN::Components::TransformComponent>(player);
        if (!trans) {
            return;
        }
        FVec3 eyeOffsetModel(0.0f, kEyeHeightMeters, 0.0f);
        if (const auto firstPerson = reg.Get<ZHLN::FirstPersonVisibilityComponent>(player); firstPerson && firstPerson->cameraInitialized) {
            eyeOffsetModel = firstPerson->smoothedEyeModel;
        }
        const FVec3 eyePos = trans->position + trans->rotation * eyeOffsetModel;

        {
            const float yawRadians = ((std::numbers::pi_v<float> / 180.0f) * view.yaw);
            const FVec3 viewFlat(std::cos(yawRadians), 0.0f, std::sin(yawRadians));
            const FVec3 facing = trans->rotation * FVec3::UnitZ();
            const FVec3 facingFlat(facing.x, 0.0f, facing.z);
            if (facingFlat.LengthSquared() > 1.0e-6f) {
                const FVec3 facingUnit   = facingFlat.Normalized();
                const float angleDegrees = ((180.0f / std::numbers::pi_v<float>) * std::acos(std::clamp(Dot(facingUnit, viewFlat), -1.0f, 1.0f)));
                if (angleDegrees > kBodyFacingThresholdDegrees) {
                    const float      turnTowards = (1.0f - std::exp(-kBodyFacingSlewSpeed * std::max(dt, 1.0e-4f))) * std::min(angleDegrees, 60.0f);
                    const float      turnSign    = Cross(facingUnit, viewFlat).y < 0.0f ? -1.0f : 1.0f;
                    const ZHLN::Quat target =
                        (ZHLN::Quat::FromAxisAngle(FVec3::UnitY(), ZHLN::DegF {turnSign * turnTowards}.ToRadians()) * trans->rotation).Normalized();
                    reg.Patch<ZHLN::Components::TransformComponent>(player, [&](auto& t) -> auto { t.rotation = target; });
                    reg.Patch<ZHLN::Character::MovementComponent>(player, [&](auto& move) {
                        move.orientation     = target;
                        move.prevOrientation = target;
                    });
                }
            }
        }

        reg.Patch<ZHLN::Components::CameraComponent>(camEnt, [&](auto& cc) -> auto {
            const auto& input = *engine.Actions();
            if (mouseCaptured || input.MouseButtonDown(ZHLN::MouseButton::Right)) {
                const ZHLN::Axis2DValue look = input.MouseDelta();
                view.yaw += look.x * kLookSensitivity;
                view.pitch = std::clamp(view.pitch - (look.y * kLookSensitivity), -89.0f, 89.0f);
            }
            cc.yaw      = ZHLN::DegF {view.yaw};
            cc.pitch    = ZHLN::DegF {view.pitch};
            cc.position = eyePos;
        });
    }

    [[nodiscard]] auto Start(ZHLN::IEngine& engine) -> std::expected<void, std::string> {
        ZHLN::CLI::LoadEnv(rigConfig);

        // 1. Resolve the selected map path and companion directories before
        // grabbing input or building host UI.
        std::filesystem::path mapPath = config.map;
        if (!std::filesystem::exists(mapPath)) {
            const std::filesystem::path altCandidate = std::filesystem::path("..") / mapPath;
            if (std::filesystem::exists(altCandidate)) {
                mapPath = altCandidate;
            }
        }
        if (!std::filesystem::exists(mapPath)) {
            return std::unexpected(
                std::format("BSP file not found: '{}' (verify that '{}' exists)", mapPath.string(), kDefaultMapPath)
            );
        }

        // Infer asset root from map location (typically <root>/maps/<map>.bsp)
        std::filesystem::path assetRoot = kDefaultAssetRoot;
        if (mapPath.has_parent_path() && mapPath.parent_path().filename() == "maps") {
            assetRoot = mapPath.parent_path().parent_path();
        } else if (!std::filesystem::exists(assetRoot) && std::filesystem::exists(std::filesystem::path("..") / assetRoot)) {
            assetRoot = std::filesystem::path("..") / assetRoot;
        }

        std::println(stderr, "[BSPSample] Target map: {}", mapPath.string());
        std::println(stderr, "[BSPSample] Asset root: {}", assetRoot.string());

        // 2. Read BSP file bytes
        auto bspBytesOpt = ReadFileBytes(mapPath);
        if (!bspBytesOpt) {
            return std::unexpected(std::format("failed to read BSP file '{}'", mapPath.string()));
        }
        const std::vector<std::byte> bspBytes = std::move(*bspBytesOpt);
        std::println(stderr, "[BSPSample] Loaded BSP file ({} KiB)", bspBytes.size() / 1024U);

        // 3. Parse BSP headers & lumps
        auto bspMapExp = ZHLN::BSP::Parse(bspBytes);
        if (!bspMapExp) {
            return std::unexpected(std::format("failed to parse BSP '{}': {}", mapPath.string(), bspMapExp.error()));
        }
        bspMap                      = std::move(*bspMapExp);
        const ZHLN::BSP::Map& map   = *bspMap;
        std::println(stderr, "[BSPSample] Map version: {}", map.version);
        std::println(
            stderr, "[BSPSample] Entities: {}, Static Props: {}, Models: {}, Displacements: {}", map.entities.size(),
            map.staticProps.size(), map.models.size(), map.dispInfos.size()
        );

        auto                      filesRef     = engine.Services()->Query<ZHLN::IAssetFileProvider>();
        auto                      importersRef = engine.Services()->Query<ZHLN::IAssetImporters>();
        ZHLN::IAssetFileProvider* files        = filesRef.Get();
        ZHLN::IAssetImporters*    importers    = importersRef.Get();

        primary = engine.WindowHost()->PrimaryWindow();
        ZHLN::FreeCam::Detach(*engine.Entities());
        if (!ZHLN::Samples::IsHeadless(engine)) {
            SetMouseCaptured(engine, true);
            std::println(stderr, "[BSPSample] Mouse captured: move to look, no button held. M releases the cursor.");
        }

        hudGui = std::make_unique<ZHLN::GUI::Context>();
        hostUI = std::make_unique<ZHLN::HostUI>(engine);
#if defined(ZHLN_HAS_FONTS)
        if (!files->VirtualFileExists(ZHLN::Fonts::kVendoredFontVirtualPath)) {
            if (const auto found = ZHLN::FS::Paths::FindDataFile(ZHLN::Fonts::kVendoredFontDataRelPath)) {
                const std::string fontsDir = found->parent_path().parent_path().string();
                (void) files->MountDirectory(std::string_view(fontsDir), "fonts", false);
            }
        }
        if (auto fontAsset = ZHLN::Fonts::LoadBakedFont(*files, ZHLN::Fonts::VendoredDefaultFontSource()); !fontAsset) {
            std::println(stderr, "[BSPSample] Font asset failed to load ({}), using embedded default.", fontAsset.error());
        } else {
            hostUI->SetBakedFont(std::move(*fontAsset));
        }
#endif

        benchmarkViewer = std::make_unique<ZHLN::Bench::Viewer>();
        benchmarkViewer->Attach(engine);

        // 5. Prepare & upload BSP world + brush submodels + static props over COM
        if (!assetRoot.empty()) {
            const std::string assetRootStr = assetRoot.string();
            (void) files->MountDirectory(std::string_view(assetRootStr), "source", true);
        }
        ZHLN::BSP::ImportOptions importOpts {
            .convertCoordinates   = true,
            .unitScale            = 0.0254f,
            .includeDisplacements = true,
            .importSkybox         = config.skybox,
            .gatherLights         = true,
            .buildColliders       = true,
            .virtualPrefix        = assetRoot.empty() ? std::string {} : std::string("source"),
            .ambientOcclusion     = false,
            .useVradLightmaps     = true,
            .ingestVradBake       = false,
        };

        const std::string virtualPath =
            assetRoot.empty() ? ("maps/" + mapPath.filename().string()) : ("source/maps/" + mapPath.filename().string());
        rigImportOpts = importOpts;
        std::println(stderr, "[BSPSample] Preparing and uploading BSP assets...");

        const auto           rawBspBytes = std::as_bytes(std::span(bspBytes));
        ZHLN::BSP::SourceVFS vfs(*files, importOpts.virtualPrefix);
        auto                 prepared = ZHLN::BSP::DecodeAssets(rawBspBytes, std::move(vfs), virtualPath, importOpts);
        if (!prepared || prepared->prefabs.empty()) {
            return std::unexpected(std::format("failed to prepare BSP assets for '{}'", virtualPath));
        }

        auto     assets          = engine.Services()->Query<ZHLN::IAssetLibrary>();
        uint64_t worldPrefabHash = 0;
        for (size_t i = 0; i < prepared->prefabs.size(); ++i) {
            auto uploaded = ZHLN::BSP::UploadAsset(*assets, *engine.Graphics(), engine.Simulation(), prepared->source, prepared->prefabs[i], {.import = importOpts, .buildBLAS = true});
            if (!uploaded) {
                if (i == 0) {
                    return std::unexpected(std::format("failed to upload world BSP asset: {}", uploaded.error()));
                }
                continue;
            }
            if (i == 0) worldPrefabHash = uploaded->hash;
            if (uploaded->hash != 0) {
                ownedTextures.insert(ownedTextures.end(), uploaded->textures.begin(), uploaded->textures.end());
            }
        }

        size_t preloadedProps = 0;
        for (const std::string& propModel: prepared->studioModels) {
            if (auto propAsset = ZHLN::BSP::LoadStudioAsset(*assets, *engine.Graphics(), prepared->source, propModel, {.import = importOpts, .buildBLAS = true})) {
                ++preloadedProps;
                if (propAsset->hash != 0) {
                    ownedTextures.insert(ownedTextures.end(), propAsset->textures.begin(), propAsset->textures.end());
                }
            }
        }
        std::println(stderr, "[BSPSample] Preloaded {} static prop model prefab(s)", preloadedProps);

        // 6. Describe and Instantiate Scene
        const ZHLN::Scene::Document sceneDesc   = ZHLN::BSP::DescribeScene(map, virtualPath, importOpts);
        auto                        instanceExp = ZHLN::Scene::Instantiate(engine, sceneDesc, *importers);
        if (!instanceExp) {
            return std::unexpected(std::format("failed to instantiate scene: {}", instanceExp.error()));
        }
        const auto& instance = *instanceExp;

        // 7. Initialize Interactive Entities (doors, buttons, triggers)
        ZHLN::Interaction::InitializeBSPEntities(engine, map, instance, importOpts);

        const bool hasPlayerStart = std::any_of(map.entities.begin(), map.entities.end(), [](const ZHLN::BSP::Entity& ent) {
            return ent.Find("classname") == "info_player_start";
        });

        FVec3 boundsMin {-50.0f, -10.0f, -50.0f};
        FVec3 boundsMax {50.0f, 50.0f, 50.0f};
        if (const auto b = assets->GetPrefabBounds(worldPrefabHash); b.HasValue() && b.Value().hasParts) {
            boundsMin = b.Value().min;
            boundsMax = b.Value().max;
        }
        const float mapRadius = std::max((boundsMax - boundsMin).Length() * 0.5f, 10.0f);
        voidTracker.Arm(boundsMin);

        // 8. Load procedural character rig
        const std::string      rigOverride = rigConfig.rig.string();
        const std::string_view rigName     = !rigOverride.empty() ? std::string_view(rigOverride) : kDefaultRigPath;
        std::string_view       rigPath     = rigName;

        std::optional<ZHLN::GLTF::Document>       rigDoc;
        ZHLN::GLTF::Asset                         rigAsset {};
        std::optional<ZHLN::Animation::PrefabRig> rigInfo;
        auto                                      tryLoadRig = [&](std::string_view candidate) -> bool {
            std::string rigVirtualPath = std::string(candidate);
            std::string tempMountDir;
            if (!files->VirtualFileExists(std::string_view(rigVirtualPath))) {
                std::filesystem::path hostPath(candidate);
                if (!std::filesystem::exists(hostPath)) {
                    if (const auto found = ZHLN::FS::Paths::FindDataFile("resources/assets/" + std::string(candidate))) {
                        hostPath = *found;
                    }
                }
                if (std::filesystem::exists(hostPath)) {
                    tempMountDir = (hostPath.has_parent_path() ? hostPath.parent_path() : std::filesystem::current_path()).string();
                    (void) files->MountDirectory(std::string_view(tempMountDir), "rig", false);
                    rigVirtualPath = "rig/" + hostPath.filename().string();
                }
            }
            auto d = ZHLN::GLTF::Read(*files, rigVirtualPath);
            if (!tempMountDir.empty()) {
                (void) files->UnmountDirectory(std::string_view(tempMountDir));
            }
            if (d) {
                for (const auto& warning: d->warnings)
                    ZHLN::Log<ZHLN::LogSeverity::Warning>("glTF: {}", warning);
            }
            if (!d) return false;
            auto u = ZHLN::GLTF::Upload(*assets, *engine.Graphics(), engine.Simulation(), *d);
            if (!u) return false;
            rigDoc   = std::move(*d);
            rigAsset = std::move(*u);
            rigInfo  = ZHLN::Animation::LoadPrefabRig(*assets, rigAsset.hash);
            if (rigAsset.ownsResources) {
                ownedTextures.insert(ownedTextures.end(), rigAsset.textures.begin(), rigAsset.textures.end());
            }
            return true;
        };
        if (!tryLoadRig(rigName) && rigName != kFallbackRigPath) {
            if (tryLoadRig(kFallbackRigPath)) rigPath = kFallbackRigPath;
        }

        const ZHLN::Locomotion::PrefabBounds rigBounds =
            rigInfo ? ZHLN::Locomotion::MeasurePrefabBounds(*rigInfo) : ZHLN::Locomotion::PrefabBounds {};
        const auto  playerHull      = ZHLN::Locomotion::FitDualShapeToBounds(rigBounds);
        const float characterHeight = rigBounds.valid ? std::max(rigBounds.GetSize().y, 0.30f) : kEyeHeightMeters;

        {
            auto&       reg = *engine.Entities();
            const FVec3 spawnFeet {sceneDesc.camera.position};
            const FVec3 spawnCenter = spawnFeet + FVec3(0.0f, 0.05f, 0.0f);

            const auto bodyRes = engine.Simulation()->CreateCharacter(
                ZHLN::Locomotion::MakeDualCollider(playerHull),
                ZHLN::Physics::CharacterBody {
                    .position         = spawnCenter.Cast<double>(),
                    .maxSlopeAngle    = ZHLN::RadF {(std::numbers::pi_v<float> / 180.0f) * 50.0f},
                    .supportingVolume = ZHLN::Physics::Plane {{0.0f, 1.0f, 0.0f}, -playerHull.GetLifterOffsetY()},
                }
            );
            if (!bodyRes.HasValue() || bodyRes.Value() == ZHLN::Physics::CharacterID {}) {
                return std::unexpected("failed to create the player CharacterVirtual body");
            }
            const ZHLN::Physics::CharacterID playerBody = bodyRes.Value();

            const ZHLN::Mat4x4 playerWorld = ZHLN::ComposeTransform(spawnCenter, ZHLN::Quat::Identity(), FVec3::One());
            player                         = reg.Spawn(
                ZHLN::Components::PlayerTagComponent {},
                ZHLN::Components::NameComponent {.name = ZHLN::String64("Player_Procedural")},
                ZHLN::Components::TransformComponent {.position = spawnCenter, .rotation = ZHLN::Quat::Identity(), .scale = FVec3::One()},
                ZHLN::Components::WorldTransformComponent {.world = playerWorld, .previous = playerWorld},
                ZHLN::Components::CharacterBodyComponent {.bodyID = playerBody},
                ZHLN::Character::InputComponent {},
                ZHLN::Character::MovementComponent {.speed = kWalkSpeedMeters}
            );
            ZHLN::Character::Attach(
                reg, player, {.speed = kWalkSpeedMeters}, {},
                ZHLN::Components::CharacterMotorComponent {.jumpSpeed = kJumpForceMeters}
            );

            const ZHLN::Entity camEnt = reg.UniqueEntity<ZHLN::Components::MainCameraTagComponent>();
            if (camEnt != ZHLN::Entity {}) {
                reg.Patch<ZHLN::Components::CameraComponent>(camEnt, [this](auto& cc) {
                    view.yaw   = cc.yaw.value;
                    view.pitch = cc.pitch.value;
                    cc.fov     = ZHLN::DegF {75.0f};
                    cc.nearZ   = 0.03f;
                });
            }

            AttachCharacterRig(engine, rigPath, rigDoc, rigInfo, rigAsset.hash, characterHeight);
            ApplyProceduralView(engine, view.firstPerson);

            ZHLN::Log(
                engine.Logger(),
                "Spawned procedural character ({}) at ({:.2f}, {:.2f}, {:.2f})",
                hasPlayerStart ? "info_player_start" : "fallback view position", spawnCenter.x, spawnCenter.y, spawnCenter.z
            );
        }

        // 9. Lighting & Post-Processing Setup
        {
            ZHLN::GraphicsSettings gfx       = engine.Graphics()->Settings();
            gfx.post.exposure                = 0.18f;
            gfx.post.tonemapper              = 1;
            gfx.environment.ambientExposure  = 1.2f;
            gfx.post.mode                    = 0;
            gfx.post.enableSSR               = 0;
            gfx.antiAliasing.mode            = ZHLN::AAMode::SMAA;
            gfx.rayTracing.enableReflections = false;
            gfx.rayTracing.enableShadows     = false;
            gfx.rayTracing.enableDiffuseGI   = false;
            gfx.rayTracing.denoiserPasses    = 0;
            gfx.shadows.width                = std::clamp(mapRadius * 2.5f, 64.0f, 2048.0f);
            gfx.shadows.resolution           = 2048;
            engine.Graphics()->ApplySettings(gfx);
        }

        if (auto* actions = engine.Actions()) {
            actions->ConfigureMap<BspInput>();
            actions->ConfigureMap<ZHLN::FreeCam::Input>();
        }
        PrintControlsBanner(virtualPath);
        return {};
    }

    void Tick(ZHLN::IEngine& engine, float dt) {
        auto&          reg     = *engine.Entities();
        const BspInput actions = engine.Actions()->Read<BspInput>();
        if (actions.quit.pressed) {
            engine.RequestClose();
            return;
        }

        if (actions.toggleFreeCam.pressed) {
            const ZHLN::Entity camEnt = reg.UniqueEntity<ZHLN::Components::MainCameraTagComponent>();
            const bool         flying = camEnt != ZHLN::Entity {} && static_cast<bool>(reg.Get<ZHLN::FreeCam::TagComponent>(camEnt));
            if (flying) {
                ZHLN::FreeCam::Detach(reg);
                SetFirstPersonView(engine, view.firstPerson);
            } else {
                ZHLN::FreeCam::Attach(reg, kFlySpeedMeters, /*lookRequiresButton=*/false);
                freeCamOwnedLook = true;
                SetFirstPersonView(engine, false);
            }
        }
        if (actions.toggleMouseCapture.pressed) {
            SetMouseCaptured(engine, !mouseCaptured);
        }
        if (actions.toggleBenchmark.pressed && benchmarkViewer) {
            benchmarkViewer->ToggleVisible();
        }
        if (actions.toggleTelemetry.pressed && benchmarkViewer) {
            benchmarkViewer->ToggleTelemetryVisible();
        }
        if (actions.logPick.pressed) {
            if (pick.hasHit) {
                ZHLN::Log(
                    engine.Logger(),
                    "CROSSHAIR hit '{}' at {:.2f} m -- pos ({:.2f}, {:.2f}, {:.2f})  normal ({:.2f}, {:.2f}, {:.2f})  body {}",
                    pick.label, pick.distance, pick.position.x, pick.position.y, pick.position.z,
                    pick.normal.x, pick.normal.y, pick.normal.z, pick.bodyIndex
                );
            } else {
                ZHLN::Log(engine.Logger(), "CROSSHAIR no hit within {:.1f} m.", kPickDistance);
            }
        }
        if (actions.toggleView.pressed) {
            ApplyProceduralView(engine, !view.firstPerson);
        }

        if (const auto cameraComp = reg.Unique<ZHLN::Components::CameraComponent>(); cameraComp) {
            const FVec3 aim = cameraComp->position + cameraComp->Forward() * kLookAtDistance;
            reg.Patch<ZHLN::ProceduralLookAtComponent>(player, [&aim](auto& lookAt) { lookAt.targetWorldPos = aim; });
        }

        if (benchmarkViewer) {
            benchmarkViewer->Tick(engine);
        }
        if (!ZHLN::Samples::IsHeadless(engine) && hostUI && hudGui) {
            hostUI->BeginFrame();
            const auto ext = engine.WindowHost()->WindowExtent(primary);
            if (ext.width > 0 && ext.height > 0) {
                DrawCrosshairHUD(engine, dt);
            }
        }
    }

    void BeforeRender(ZHLN::IEngine& engine, float dt) {
        auto&              reg    = *engine.Entities();
        const ZHLN::Entity camEnt = reg.UniqueEntity<ZHLN::Components::MainCameraTagComponent>();
        if (camEnt != ZHLN::Entity {} && reg.Get<ZHLN::FreeCam::TagComponent>(camEnt)) {
            ZHLN::FreeCam::Seed(reg);
        } else {
            FirstPersonCameraStep(engine, dt);
        }
    }

    void AfterTick(ZHLN::IEngine& engine, float) {
        UpdatePlayerRigAmbientCube(engine);
        UpdateCrosshairPick(engine);
        voidTracker.Poll(*engine.Entities(), player);
    }

    void Stop(ZHLN::IEngine& engine) {
        bspMap.reset();
        player = ZHLN::Entity {};
        playerRigParts.clear();
        benchmarkViewer.reset();
        hostUI.reset();
        hudGui.reset();
        engine.ClearScene();
        ZHLN::Samples::UnloadTextures(*engine.Graphics(), ownedTextures);
        ZHLN::Log(engine.Logger(), "Exiting cleanly.");
    }
};

} // namespace

auto main(int argc, char* argv[]) -> int {
    BspConfig config {};

    ZHLN::App app(ZHLN::EngineConfig {
        .physics = {.maxBodies = 16384, .maxBodyPairs = 32768, .maxContactConstraints = 16384},
        .appName = "Zahlen :: gm_murder_drones",
    });
    return app.WithConfig(config)
        .LoadPlugin("assets")
        .AddSystem<&ZHLN::FreeCam::UpdateSystem>(ZHLN::System::Stage::Render, ZHLN::System::Placement::Before, "CameraSystem")
        .AddLayer(BSPSampleLayer {.config = config})
        .AddLayer(ZHLN::Interaction::Layer {})
        .AddLayer(ZHLN::ProceduralAnimation::Layer {})
        .AddLayer(ZHLN::Character::Layer {})
        .AddLayer(ZHLN::CameraRig::Layer {})
        .Main(argc, argv);
}
