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
#include <Zahlen/HostAssets.hpp>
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
#include <Zahlen/Render/RenderIDs.hpp>
#include <Zahlen/Render/Types.hpp>
#include <Zahlen/Render/Vertex.hpp>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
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

// A headless engine and the host asset context that feeds it. `assets` is the
// same object a sample creates: it owns the mounts and the importer registry,
// and a test that touches bytes names it exactly the way a host does. The
// context is declared first and declared next to the engine so it outlives
// every scene and prefab built from it.
struct HostEngine {
    COM::Ref<Host::HostAssets> assets;
    COM::Ref<COM::IEngine>     engine;
};

[[nodiscard]] auto CreateHostEngine(const EngineConfig& cfg) -> std::expected<HostEngine, ErrorCode>;

[[nodiscard]] auto CreateHostEngine(
    std::string_view appName        = "HeadlessTest",
    uint32_t         width          = 160,
    uint32_t         height         = 120,
    ValidationMode   validationMode = ValidationMode::Off,
    LogLevel         logLevel       = LogLevel::Quiet
) -> std::expected<HostEngine, ErrorCode>;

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

// The camera pose a suite captures from, as a value. PatchCamera fills in the
// fields a suite names; PlaceCamera writes the whole pose.
struct CameraSetup {
    FVec3 position;
    float yawDegrees;
    float pitchDegrees;
    float fovDegrees;
};

// Post-processing and environment state a capture depends on.
//
// A recipe value is a complete state: every field holds a value, and none of
// them stands in for "leave this alone". A suite that changes one knob names
// that one field in PatchCaptureSettings, which reads the live settings, applies
// the assignments and writes the whole value back -- so the knobs the suite did
// not name keep what they had, and a one-knob toggle cannot reset the other
// twenty-three. Because there is no empty state, there is also no call site that
// has to spell a type inside a braced list to make a partial list bind.
struct CaptureSettings {
    bool     antialiasing;
    bool     fullBright;
    bool     screenSpaceReflections;
    bool     rayTracedReflections;
    bool     rayTracedShadows;
    int      postMode;
    float    exposure;
    float    ambientExposure;
    int      tonemapper;
    float    vignetteIntensity;
    float    vignettePower;
    float    glowIntensity;
    float    bloomStrength;
    float    giIntensity;
    int      giSamples;
    float    aoRadius;
    float    aoBias;
    float    aoPower;
    float    shadowWidth;
    float    shadowSunSize;
    uint32_t shadowResolution;
    FVec4    skyZenith;
    FVec4    skyHorizon;
    FVec4    skyGround;
};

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

// Which kind of light a setup describes. Its own classification rather than
// LightType, so adding or renaming one in Render/Types.hpp does not reach a
// suite; the mapping is one switch in TestScene.cpp.
enum class LightKind : uint8_t {
    Sun,
    Directional,
    Point,
    Spot,
    Area,
};

// A light, as a complete value: where it sits and how it is oriented, what it
// points at, and the fields the lighting system reads. AddLight spawns one,
// PlaceLight writes one onto an entity that already exists, PatchLight reads
// the live one, lets `patch` name the fields that change and writes it back,
// and LightOf reads one for an assertion.
//
// `direction` points *toward* the light, which is what the shaders read, and is
// normalized on the way into the component. Cone angles are degrees here and
// radians there. `points` (an area light's packed matrix) and `baked` (what the
// map compiler claimed) are not authored by a suite, so they stay out of the
// value: a patch writes the fields below and leaves those two alone.
struct LightSetup {
    LightKind kind {LightKind::Point};
    FVec3     position {};
    Quat      rotation {Quat::Identity()};
    FVec3     direction {0.0f, 0.0f, 1.0f};
    FVec3     color {1.0f, 1.0f, 1.0f};
    float     intensity {220.0f};
    float     range {30.0f};
    float     radius {};
    bool      castsShadow {false};
    bool      pinned {false};
    bool      twoSided {false};
    // Spot cone half-angles from the axis. Zero means no authored cone, which
    // the packer turns into the full-sphere sentinel.
    float     innerConeDegrees {};
    float     outerConeDegrees {};
};

// A fresh engine's own values, as a complete recipe value. A suite that asserts
// absolute pixels starts from here and names every field it depends on.
[[nodiscard]] auto DefaultCaptureSettings() -> CaptureSettings;

// The live values. Reading and writing both live behind these two, so a suite
// never spells a GraphicsSettings or CameraComponent field name itself.
[[nodiscard]] auto CaptureSettingsOf(COM::IEngine& engine) -> CaptureSettings;
[[nodiscard]] auto CameraSetupOf(COM::IEngine& engine) -> CameraSetup;
[[nodiscard]] auto CameraSetupOf(COM::IEntities& entities) -> CameraSetup;

[[nodiscard]] auto ApplyCaptureSettings(COM::IEngine& engine, const CaptureSettings& settings) -> bool;
[[nodiscard]] auto PlaceCamera(COM::IEngine& engine, const CameraSetup& camera) -> bool;
// Same recipe for a suite that already holds the entity registry.
[[nodiscard]] auto PlaceCamera(COM::IEntities& entities, const CameraSetup& camera) -> bool;

// Read the live value, let `patch` name the fields that change, write the whole
// value back. A one-knob toggle is `capture.postMode = 2` and nothing else.
template <typename Patch>
[[nodiscard]] auto PatchCaptureSettings(COM::IEngine& engine, Patch&& patch) -> bool {
    CaptureSettings settings = CaptureSettingsOf(engine);
    patch(settings);
    return ApplyCaptureSettings(engine, settings);
}

template <typename Patch>
[[nodiscard]] auto PatchCamera(COM::IEntities& entities, Patch&& patch) -> bool {
    CameraSetup camera = CameraSetupOf(entities);
    patch(camera);
    return PlaceCamera(entities, camera);
}

template <typename Patch>
[[nodiscard]] auto PatchCamera(COM::IEngine& engine, Patch&& patch) -> bool {
    COM::IEntities* entities = engine.Entities();
    if (entities == nullptr) {
        return false;
    }
    return PatchCamera(*entities, patch);
}

[[nodiscard]] auto AddSun(COM::IEngine& engine, const SunSetup& sun) -> Entity;
[[nodiscard]] auto AddPointLight(COM::IEngine& engine, const PointLightSetup& light) -> Entity;

// The general light recipe the two above are built on. A missing light reads as
// an absence of value -- unlike a field, which always holds one.
[[nodiscard]] auto AddLight(COM::IEntities& entities, const LightSetup& light) -> Entity;
[[nodiscard]] auto AddLight(COM::IEngine& engine, const LightSetup& light) -> Entity;
[[nodiscard]] auto LightOf(COM::IEntities& entities, Entity entity) -> std::optional<LightSetup>;
[[nodiscard]] auto PlaceLight(COM::IEntities& entities, Entity entity, const LightSetup& light) -> bool;

// Every entity carrying a light, for a suite that counts them instead of
// naming the component in a query.
[[nodiscard]] auto LightEntities(COM::IEntities& entities) -> std::vector<Entity>;

template <typename Patch>
[[nodiscard]] auto PatchLight(COM::IEntities& entities, Entity entity, Patch&& patch) -> bool {
    std::optional<LightSetup> light = LightOf(entities, entity);
    if (!light.has_value()) {
        return false;
    }
    patch(*light);
    return PlaceLight(entities, entity, *light);
}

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
