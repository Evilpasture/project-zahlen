// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Compiled scene, graphics, simulation, and factory adapters for tests.
//
// Behavioral, pixel, and host suites construct fixtures through this boundary
// so COM interface or factory evolution edits one translation unit
// (tests/helpers/TestScene.cpp) rather than dozens of test files. Direct COM
// and Physics contract suites (TestCOM*, TestPhysics) intentionally bypass it.

#include <Zahlen/COM/AssetTypes.hpp>
#include <Zahlen/COM/IAssetLibrary.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IErrorRegistry.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/COM/ILogicWorld.hpp>
#include <Zahlen/COM/ISimulation.hpp>
#include <Zahlen/COM/Types.hpp>
#include <Zahlen/Config.hpp>
#include <Zahlen/Core/AssetID.hpp>
#include <Zahlen/Core/COM/Ref.hpp>
#include <Zahlen/Core/ErrorCode.hpp>
#include <Zahlen/ECS/Entity.hpp>
#include <Zahlen/Math/Quat.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/Math/Vec4.hpp>
#include <Zahlen/Physics/PhysicsIDs.hpp>
#include <Zahlen/Render/GraphicsSettings.hpp>
#include <Zahlen/Render/GpuEnums.hpp>
#include <Zahlen/Render/RenderIDs.hpp>
#include <Zahlen/Render/Types.hpp>
#include <Zahlen/Render/Vertex.hpp>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

namespace ZHLN::Test {

// Fault-injection and resource-lifetime decorator for asset-upload rollback
// tests. Keeps the full IGraphicsDevice forwarding surface inside TestScene.cpp
// so vtable evolution never spills into test headers or suites.
class GraphicsRollbackProbe {
  public:
    explicit GraphicsRollbackProbe(COM::IGraphicsDevice& next);
    ~GraphicsRollbackProbe();

    GraphicsRollbackProbe(const GraphicsRollbackProbe&)                    = delete;
    auto operator=(const GraphicsRollbackProbe&) -> GraphicsRollbackProbe& = delete;

    [[nodiscard]] auto Device() noexcept -> COM::IGraphicsDevice&;
    operator COM::IGraphicsDevice&() noexcept {
        return Device();
    }

    void SetFailMaterial(bool fail) noexcept;

    [[nodiscard]] auto CreatedMeshes() const noexcept -> uint32_t;
    [[nodiscard]] auto DestroyedMeshes() const noexcept -> uint32_t;
    [[nodiscard]] auto CreatedTextures() const noexcept -> uint32_t;
    [[nodiscard]] auto UnloadedTextures() const noexcept -> uint32_t;

  private:
    struct Impl;
    std::unique_ptr<Impl> _impl;
};

} // namespace ZHLN::Test

namespace ZHLN::Test::Scene {

// --- Engine, LogicWorld, ErrorRegistry, & Stub Factories ---

[[nodiscard]] auto CreateHeadlessEngine(const EngineConfig& cfg) -> std::expected<COM::Ref<COM::IEngine>, ErrorCode>;

[[nodiscard]] auto CreateHeadlessEngine(
    std::string_view appName        = "HeadlessTest",
    uint32_t         width          = 160,
    uint32_t         height         = 120,
    ValidationMode   validationMode = ValidationMode::Off,
    LogLevel         logLevel       = LogLevel::Quiet
) -> std::expected<COM::Ref<COM::IEngine>, ErrorCode>;

[[nodiscard]] auto CreateLogicWorld() -> std::expected<COM::Ref<COM::ILogicWorld>, ErrorCode>;

[[nodiscard]] auto MakeErrorRegistry(COM::IErrorRegistry* seed = nullptr) -> COM::Ref<COM::IErrorRegistry>;

[[nodiscard]] auto MakeNullEngine() -> COM::Ref<COM::IEngine>;

void ResetScene(COM::IEngine& engine);
// Anti-aliasing is the one capture setting that needs its own setter pair (the
// engine rebuilds history buffers on a mode change), so it gets its own recipe
// entry point rather than a GraphicsSettings write.
void SetAntialiasing(COM::IEngine& engine, AAMode mode);
void DisableAA(COM::IEngine& engine);

// --- Scenario recipes -------------------------------------------------------
//
// A pixel or behavioural suite states *which scene it captures*, not how
// GraphicsSettings, the camera singleton and the light components happen to be
// laid out today. The recipes below are the one place a render suite names
// those three surfaces, so a renamed settings field, a moved camera pose or a
// reshaped light component edits this translation unit instead of every suite
// that paints a picture.
//
// configure/check_test_scene_coupling.py keeps tests/render/ from writing
// PatchSettings directly, and tests/README.md states the shape a new suite takes.
// Neither is a ceiling on existing files: the recipe is here to be used, not to
// be audited.

// Same rule as CaptureSettings: nothing is written until a suite names it, so
// `.fovDegrees = 60.0f` narrows the field of view and leaves the pose the scene
// builder established alone.
struct CameraSetup {
    std::optional<FVec3> position;
    std::optional<float> yawDegrees;
    std::optional<float> pitchDegrees;
    std::optional<float> fovDegrees;
};

// Post-processing and environment state a capture depends on.
//
// Every field is disengaged until a suite names it, and ApplyCaptureSettings
// writes only the engaged ones. That is what makes a recipe usable for a mid-test
// toggle as well as for scene setup: `{.postMode = 2}` changes the GI mode and
// leaves the exposure, the AO radius and the anti-aliasing mode a previous call
// established alone. A suite that wants a known starting point states it; a
// suite that flips one knob does not silently reset the other twenty-three.
struct CaptureSettings {
    std::optional<bool>     antialiasing;
    std::optional<bool>     fullBright;
    std::optional<bool>     screenSpaceReflections;
    std::optional<bool>     rayTracedReflections;
    std::optional<bool>     rayTracedShadows;
    std::optional<int>      postMode;
    std::optional<float>    exposure;
    std::optional<float>    ambientExposure;
    std::optional<int>      tonemapper;
    std::optional<float>    vignetteIntensity;
    std::optional<float>    vignettePower;
    std::optional<float>    glowIntensity;
    std::optional<float>    bloomStrength;
    std::optional<float>    giIntensity;
    std::optional<int>      giSamples;
    std::optional<float>    aoRadius;
    std::optional<float>    aoBias;
    std::optional<float>    aoPower;
    std::optional<float>    shadowWidth;
    std::optional<float>    shadowSunSize;
    std::optional<uint32_t> shadowResolution;
    std::optional<FVec4>    skyZenith;
    std::optional<FVec4>    skyHorizon;
    std::optional<FVec4>    skyGround;
};

// Every GraphicsSettings field above, at the engine's own defaults. A suite that
// asserts absolute pixels starts from this; `.capture = CompleteCaptureSettings()`
// in a LitSceneSetup is the whole-scene form.
[[nodiscard]] auto CompleteCaptureSettings() -> CaptureSettings;

struct SunSetup {
    FVec3 position {0.0f, 40.0f, 30.0f};
    FVec3 rotationDegrees {45.0f, 0.0f, 0.0f};
    FVec3 direction {0.0f, 0.6f, 0.8f};
    FVec3 color {1.0f, 1.0f, 1.0f};
    float intensity {220.0f};
};

struct PointLightSetup {
    FVec3 position {};
    FVec3 color {1.0f, 1.0f, 1.0f};
    float intensity {800.0f};
    float range {30.0f};
    bool  castsShadow {false};
};

struct LitSceneSetup {
    CameraSetup     camera {};
    CaptureSettings capture {};
    SunSetup        sun {};
    bool            addSun {true};
};

[[nodiscard]] auto ApplyCaptureSettings(COM::IEngine& engine, const CaptureSettings& settings) -> bool;
[[nodiscard]] auto PlaceCamera(COM::IEngine& engine, const CameraSetup& camera) -> bool;
// Same recipe for a suite that already holds the entity registry.
[[nodiscard]] auto PlaceCamera(COM::IEntities& entities, const CameraSetup& camera) -> bool;
[[nodiscard]] auto AddSun(COM::IEngine& engine, const SunSetup& sun) -> Entity;
[[nodiscard]] auto AddPointLight(COM::IEngine& engine, const PointLightSetup& light) -> Entity;
// Applies the capture settings, then the camera, then (optionally) the sun.
[[nodiscard]] auto SetupLitScene(COM::IEngine& engine, const LitSceneSetup& setup) -> bool;

// --- Primitive Scene Spawning (returns Entity{} on failure; discardable for scenery) ---

auto AddFloor(
    COM::IEngine& engine,
    float         extent = 120.0f,
    FVec4         color  = {0.55f, 0.55f, 0.58f, 1.0f}
) -> Entity;

auto AddFloor(
    COM::IEngine& engine,
    float         extent,
    FVec4         color,
    MaterialID    material,
    DVec3         position = {},
    Quat          rotation = Quat::Identity()
) -> Entity;

auto AddFloor(
    COM::IEngine& engine,
    float         extent,
    FVec4         color,
    float         roughness,
    float         metallic = 0.0f
) -> Entity;

auto AddPlane(
    COM::IEngine& engine,
    float         extent,
    FVec4         color,
    DVec3         position,
    Quat          rotation  = Quat::Identity(),
    float         roughness = 0.5f,
    float         metallic  = 0.0f,
    DrawFlags     flags     = DrawFlags::None,
    FVec3         scale     = {1.0f, 1.0f, 1.0f}
) -> Entity;

auto AddStaticFloor(
    COM::IEngine& engine,
    float         extent = 120.0f,
    FVec4         color  = {0.55f, 0.55f, 0.58f, 1.0f}
) -> Entity;

auto AddBox(
    COM::IEngine& engine,
    FVec3         halfExtents,
    DVec3         position = {},
    Quat          rotation = Quat::Identity(),
    DrawFlags     flags    = DrawFlags::None
) -> Entity;

auto AddBox(
    COM::IEngine& engine,
    FVec3         halfExtents,
    DVec3         position,
    MaterialID    material,
    Quat          rotation = Quat::Identity(),
    DrawFlags     flags    = DrawFlags::None
) -> Entity;

auto AddBox(
    COM::IEngine&              engine,
    FVec3                      halfExtents,
    DVec3                      position,
    const COM::MaterialConfig& material,
    Quat                       rotation = Quat::Identity(),
    DrawFlags                  flags    = DrawFlags::None
) -> Entity;

auto AddColoredBox(
    COM::IEngine& engine,
    FVec3         halfExtents,
    DVec3         position,
    FVec4         color,
    float         roughness = 0.5f,
    float         metallic  = 0.0f,
    Quat          rotation  = Quat::Identity(),
    DrawFlags     flags     = DrawFlags::None
) -> Entity;

auto AddStaticBox(
    COM::IEngine& engine,
    FVec3         halfExtents,
    DVec3         position,
    FVec4         color    = {0.8f, 0.4f, 0.2f, -1.0f},
    Quat          rotation = Quat::Identity()
) -> Entity;

auto AddDynamicBox(
    COM::IEngine& engine,
    FVec3         halfExtents,
    DVec3         position,
    Quat          rotation = Quat::Identity()
) -> Entity;

auto AddSphere(
    COM::IEngine& engine,
    float         radius,
    DVec3         position = {},
    DrawFlags     flags    = DrawFlags::None
) -> Entity;

auto AddSphere(
    COM::IEngine& engine,
    float         radius,
    DVec3         position,
    MaterialID    material,
    DrawFlags     flags = DrawFlags::None
) -> Entity;

auto AddSphere(
    COM::IEngine&              engine,
    float                      radius,
    DVec3                      position,
    const COM::MaterialConfig& material,
    DrawFlags                  flags = DrawFlags::None
) -> Entity;

// --- Prefab Instantiation ---

[[nodiscard]] auto SpawnPrefab(
    COM::IAssetLibrary&   assets,
    uint64_t              hash,
    COM::PrefabSpawnFlags flags = COM::PrefabSpawnFlags::None
) -> std::vector<Entity>;

[[nodiscard]] auto SpawnPrefab(
    COM::IEngine&         engine,
    uint64_t              hash,
    COM::PrefabSpawnFlags flags = COM::PrefabSpawnFlags::None
) -> std::vector<Entity>;

[[nodiscard]] auto SpawnPrefab(
    COM::IAssetLibrary&   assets,
    std::string_view      uri,
    COM::PrefabSpawnFlags flags = COM::PrefabSpawnFlags::None
) -> std::vector<Entity>;

auto SpawnPrefabAt(
    COM::IEngine&         engine,
    uint64_t              hash,
    DVec3                 position,
    MaterialID            material = {},
    COM::PrefabSpawnFlags flags    = COM::PrefabSpawnFlags::None
) -> std::vector<Entity>;

[[nodiscard]] auto SpawnStaticPrefab(
    COM::IAssetLibrary&   assets,
    uint64_t              hash,
    DVec3                 position = {},
    COM::PrefabSpawnFlags flags    = COM::PrefabSpawnFlags::None
) -> std::vector<Entity>;

// --- Materials ---

[[nodiscard]] auto MakeMat(
    COM::IGraphicsDevice&      gfx,
    const COM::MaterialConfig& config
) -> MaterialID;

[[nodiscard]] auto MakeMat(
    COM::IEngine&              engine,
    const COM::MaterialConfig& config
) -> MaterialID;

[[nodiscard]] auto MakeMat(
    COM::IGraphicsDevice& gfx,
    FVec4                 baseColor,
    float                 roughness = 0.5f,
    float                 metallic  = 0.0f,
    FVec3                 emissive  = {0.0f, 0.0f, 0.0f}
) -> MaterialID;

[[nodiscard]] auto MakeMat(
    COM::IEngine& engine,
    FVec4         baseColor,
    float         roughness = 0.5f,
    float         metallic  = 0.0f,
    FVec3         emissive  = {0.0f, 0.0f, 0.0f}
) -> MaterialID;

[[nodiscard]] auto MakeMat(
    COM::IGraphicsDevice&                  gfx,
    const COM::MaterialConfig&             config,
    const COM::MaterialTransmissionDesc&   transmission
) -> MaterialID;

[[nodiscard]] auto MakeMat(
    COM::IGraphicsDevice&                gfx,
    const COM::MaterialConfig&           config,
    const COM::MaterialAnisotropyDesc&   anisotropy
) -> MaterialID;

[[nodiscard]] auto RegisterMat(
    COM::IGraphicsDevice&                        gfx,
    MaterialID                                   id,
    const COM::MaterialConfig&                   config,
    std::span<const COM::MaterialSlotTransform>  transforms = {}
) -> bool;

// --- Textures ---

[[nodiscard]] auto MakeTex(
    COM::IGraphicsDevice&      gfx,
    Extent2D                   extent,
    std::span<const std::byte> rgba8,
    bool                       isSRGB       = true,
    bool                       generateMips = true
) -> TextureID;

[[nodiscard]] auto MakeTex(
    COM::IGraphicsDevice&    gfx,
    Extent2D                 extent,
    std::span<const uint8_t> rgba8,
    bool                     isSRGB       = true,
    bool                     generateMips = true
) -> TextureID;

[[nodiscard]] auto MakeTex(
    COM::IGraphicsDevice&     gfx,
    Extent2D                  extent,
    std::span<const uint32_t> rgba8,
    bool                      isSRGB       = true,
    bool                      generateMips = true
) -> TextureID;

[[nodiscard]] auto MakeNamedTex(
    COM::IGraphicsDevice&      gfx,
    std::string_view           name,
    Extent2D                   extent,
    std::span<const std::byte> rgba8,
    bool                       isSRGB       = true,
    bool                       generateMips = true
) -> TextureID;

[[nodiscard]] auto MakeNamedTex(
    COM::IGraphicsDevice&    gfx,
    std::string_view         name,
    Extent2D                 extent,
    std::span<const uint8_t> rgba8,
    bool                     isSRGB       = true,
    bool                     generateMips = true
) -> TextureID;

[[nodiscard]] auto MakeNamedTex(
    COM::IGraphicsDevice&     gfx,
    std::string_view          name,
    Extent2D                  extent,
    std::span<const uint32_t> rgba8,
    bool                      isSRGB       = true,
    bool                      generateMips = true
) -> TextureID;

[[nodiscard]] auto MakeCubeTex(
    COM::IGraphicsDevice&                          gfx,
    std::span<const std::span<const std::byte>, 6> faces,
    uint32_t                                       side
) -> TextureID;

[[nodiscard]] auto MakeRenderTex(
    COM::IGraphicsDevice& gfx,
    Extent2D              extent,
    bool                  hdr = false
) -> TextureID;

// --- Meshes & Buffers ---

[[nodiscard]] auto UploadMesh(
    COM::IGraphicsDevice&       gfx,
    const COM::MeshStreamsDesc& streams,
    bool                        buildBLAS = false
) -> MeshID;

[[nodiscard]] auto UploadIndexedMesh(
    COM::IGraphicsDevice&               gfx,
    std::span<const VertexPosition>     positions,
    std::span<const uint32_t>           indices,
    std::span<const VertexTangentFrame> tangentFrames = {},
    std::span<const VertexSurface>      surfaces      = {},
    bool                                buildBLAS     = false
) -> MeshID;

[[nodiscard]] auto MakeBoxMesh(
    COM::IGraphicsDevice& gfx,
    FVec3                 halfExtents,
    FVec4                 color     = {0.8f, 0.4f, 0.2f, 1.0f},
    bool                  buildBLAS = false
) -> MeshID;

[[nodiscard]] auto MakePlaneMesh(
    COM::IGraphicsDevice& gfx,
    float                 extent    = 10.0f,
    FVec4                 color     = {0.6f, 0.6f, 0.6f, 1.0f},
    bool                  buildBLAS = false
) -> MeshID;

[[nodiscard]] auto MakeConeMesh(
    COM::IGraphicsDevice& gfx,
    float                 radius    = 0.5f,
    float                 height    = 1.0f,
    FVec4                 color     = {0.8f, 0.4f, 0.2f, 1.0f},
    bool                  buildBLAS = false
) -> MeshID;

[[nodiscard]] auto AllocBuffer(
    COM::IGraphicsDevice& gfx,
    BufferUsage           usage,
    size_t                byteSize,
    uint32_t              elementStride = 1
) -> BufferID;

[[nodiscard]] auto MakeBuffer(
    COM::IGraphicsDevice&      gfx,
    BufferUsage                usage,
    std::span<const std::byte> initialData,
    uint32_t                   elementStride = 1
) -> BufferID;

// --- Simulation Bodies & Characters (for non-physics behavioral suites) ---

auto AddStaticBoxBody(
    COM::ISimulation& sim,
    FVec3             halfExtents,
    DVec3             position = {},
    Quat              rotation = Quat::Identity()
) -> Physics::StaticBodyID;

auto AddStaticMeshBody(
    COM::ISimulation& sim,
    CollisionAssetID  meshAsset,
    DVec3             position = {},
    Quat              rotation = Quat::Identity()
) -> Physics::StaticBodyID;

auto AddKinematicBoxBody(
    COM::ISimulation& sim,
    FVec3             halfExtents,
    DVec3             position = {},
    Quat              rotation = Quat::Identity()
) -> Physics::KinematicBodyID;

auto AddDynamicBoxBody(
    COM::ISimulation& sim,
    FVec3             halfExtents,
    DVec3             position = {},
    Quat              rotation = Quat::Identity()
) -> Physics::DynamicBodyID;

auto AddCharacter(
    COM::ISimulation& sim,
    DVec3             position
) -> Physics::CharacterID;

} // namespace ZHLN::Test::Scene
