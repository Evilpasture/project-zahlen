// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "helpers/TestScene.hpp"

#include <Zahlen/COM/EngineFactory.hpp>
#include <Zahlen/COM/GraphicsTypes.hpp>
#include <Zahlen/COM/HostTypes.hpp>
#include <Zahlen/COM/IAssetLibrary.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/LogicWorldFactory.hpp>
#include <Zahlen/Core/COM/ArrayView.hpp>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Core/COM/Contract.hpp>
#include <Zahlen/Core/COM/IObject.hpp>
#include <Zahlen/Core/COM/Types.hpp>
#include <Zahlen/Core/LogLevel.hpp>
#include <Zahlen/Core/String.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/Engine/SceneSpawn.hpp>
#include <Zahlen/HostAssets.hpp>
#include <Zahlen/Math/Angles.hpp>
#include <Zahlen/Math/Camera.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include <Zahlen/Physics/PhysicsShapes.hpp>
#include <Zahlen/Physics/PhysicsValues.hpp>
#include <Zahlen/Render/GeometryPrimitives.hpp>
#include <Zahlen/Render/GraphicsSettings.hpp>
#include <algorithm>
#include <array>
#include <initializer_list>
#include <bit>
#include <cmath>
#include <utility>

namespace {

class ForwardingGraphicsProbe final: public ZHLN::COM::IGraphicsDevice {
  public:
    ZHLN::COM::IGraphicsDevice& next;
    bool                        failMaterial     = false;
    // A mesh is a buffer set now, so "how many meshes were created" is
    // "how many vertex streams were uploaded".
    uint32_t                    createdMeshes    = 0;
    uint32_t                    destroyedMeshes  = 0;
    uint32_t                    createdTextures  = 0;
    uint32_t                    unloadedTextures = 0;

    explicit ForwardingGraphicsProbe(ZHLN::COM::IGraphicsDevice& target) noexcept: next(target) {
    }

    auto AddRef() noexcept -> uint32_t override {
        return 1;
    }
    auto Release() noexcept -> uint32_t override {
        return 1;
    }
    auto QueryRaw(ZHLN::COM::InterfaceID) noexcept -> void* override {
        return nullptr;
    }

    void SetResolution(ZHLN::Extent2D resolution) noexcept override {
        next.SetResolution(resolution);
    }
    void SetViewport(ZHLN::ViewportRect viewport) noexcept override {
        next.SetViewport(viewport);
    }
    auto Viewport() const noexcept -> ZHLN::ViewportRect override {
        return next.Viewport();
    }
    auto FrameIndex() const noexcept -> uint32_t override {
        return next.FrameIndex();
    }
    auto GetDeviceInfo() const noexcept -> ZHLN::COM::GraphicsDeviceInfo override {
        return next.GetDeviceInfo();
    }
    void ApplySettings(ZHLN::COM::Span<const ZHLN::COM::SettingEntry> entries) noexcept override {
        next.ApplySettings(entries);
    }
    auto GetSetting(uint64_t keyHash) const noexcept -> ZHLN::COM::Option<ZHLN::COM::SettingEntry> override {
        return next.GetSetting(keyHash);
    }
    auto SnapshotSettingsRaw() const noexcept -> ZHLN::COM::IArrayView<ZHLN::COM::SettingEntry>* override {
        return next.SnapshotSettingsRaw();
    }

    auto PipelineBinaryDataRaw() const noexcept -> ZHLN::COM::Result<ZHLN::COM::IArrayView<uint8_t>*> override {
        return next.PipelineBinaryDataRaw();
    }

    auto AllocateBuffer(ZHLN::BufferUsage usage, size_t byteSize, uint32_t stride) noexcept
        -> ZHLN::COM::Result<ZHLN::BufferID> override {
        return next.AllocateBuffer(usage, byteSize, stride);
    }
    auto CreateBuffer(
        ZHLN::BufferUsage                 usage,
        ZHLN::COM::Span<const std::byte>  initialData,
        uint32_t                          stride
    ) noexcept -> ZHLN::COM::Result<ZHLN::BufferID> override {
        const auto created = next.CreateBuffer(usage, initialData, stride);
        if (created.HasValue() && usage == ZHLN::BufferUsage::Vertex)
            ++createdMeshes;
        return created;
    }
    void DestroyBuffer(ZHLN::BufferID handle) noexcept override {
        ++destroyedMeshes;
        next.DestroyBuffer(handle);
    }
    auto UpdateBuffer(ZHLN::BufferID handle, ZHLN::COM::Span<const std::byte> data) noexcept
        -> ZHLN::COM::Result<void> override {
        return next.UpdateBuffer(handle, data);
    }

    auto CreateTexture(
        ZHLN::Extent2D                   extent,
        ZHLN::COM::Span<const std::byte> rgba8,
        bool                             isSRGB,
        bool                             generateMips
    ) noexcept -> ZHLN::COM::Result<ZHLN::TextureID> override {
        const auto result = next.CreateTexture(extent, rgba8, isSRGB, generateMips);
        if (result.HasValue())
            ++createdTextures;
        return result;
    }
    auto CreateNamedTexture(
        ZHLN::COM::StringView            name,
        ZHLN::Extent2D                   extent,
        ZHLN::COM::Span<const std::byte> rgba8,
        bool                             isSRGB,
        bool                             generateMips
    ) noexcept -> ZHLN::COM::Result<ZHLN::TextureID> override {
        const auto result = next.CreateNamedTexture(name, extent, rgba8, isSRGB, generateMips);
        if (result.HasValue())
            ++createdTextures;
        return result;
    }
    auto CreateHDRTexture(
        ZHLN::Extent2D               extent,
        ZHLN::COM::Span<const float> rgbaFloats,
        bool                         generateMips
    ) noexcept -> ZHLN::COM::Result<ZHLN::TextureID> override {
        const auto result = next.CreateHDRTexture(extent, rgbaFloats, generateMips);
        if (result.HasValue())
            ++createdTextures;
        return result;
    }
    auto CreateNamedHDRTexture(
        ZHLN::COM::StringView        name,
        ZHLN::Extent2D               extent,
        ZHLN::COM::Span<const float> rgbaFloats,
        bool                         generateMips
    ) noexcept -> ZHLN::COM::Result<ZHLN::TextureID> override {
        const auto result = next.CreateNamedHDRTexture(name, extent, rgbaFloats, generateMips);
        if (result.HasValue())
            ++createdTextures;
        return result;
    }
    auto CreateHDRTexture16F(
        ZHLN::Extent2D                  extent,
        ZHLN::COM::Span<const uint16_t> rgba16f,
        bool                            generateMips
    ) noexcept -> ZHLN::COM::Result<ZHLN::TextureID> override {
        const auto result = next.CreateHDRTexture16F(extent, rgba16f, generateMips);
        if (result.HasValue())
            ++createdTextures;
        return result;
    }
    auto CreateNamedHDRTexture16F(
        ZHLN::COM::StringView           name,
        ZHLN::Extent2D                  extent,
        ZHLN::COM::Span<const uint16_t> rgba16f,
        bool                            generateMips
    ) noexcept -> ZHLN::COM::Result<ZHLN::TextureID> override {
        const auto result = next.CreateNamedHDRTexture16F(name, extent, rgba16f, generateMips);
        if (result.HasValue())
            ++createdTextures;
        return result;
    }
    void UnloadTexture(ZHLN::TextureID handle) noexcept override {
        ++unloadedTextures;
        next.UnloadTexture(handle);
    }

    auto CreateMaterial(const ZHLN::COM::ChainInNode* descChain) noexcept
        -> ZHLN::COM::Result<ZHLN::MaterialID> override {
        if (failMaterial)
            return ZHLN::COM::Error::InvalidArgument;
        return next.CreateMaterial(descChain);
    }
    auto RegisterMaterial(ZHLN::MaterialID id, const ZHLN::COM::ChainInNode* descChain) noexcept
        -> ZHLN::COM::Result<void> override {
        if (failMaterial)
            return ZHLN::COM::Error::InvalidArgument;
        return next.RegisterMaterial(id, descChain);
    }
    auto GetMaterial(ZHLN::MaterialID id) const noexcept
        -> ZHLN::COM::Result<ZHLN::COM::MaterialConfig> override {
        return next.GetMaterial(id);
    }
    auto InspectMaterialRaw(ZHLN::MaterialID id) const noexcept
        -> ZHLN::COM::Result<ZHLN::COM::IMaterialView*> override {
        return next.InspectMaterialRaw(id);
    }
    void UnregisterMaterial(ZHLN::MaterialID id) noexcept override {
        next.UnregisterMaterial(id);
    }

    auto BuildBufferBLAS(ZHLN::BufferID positions, uint32_t vertexCount, ZHLN::BufferID indices, uint32_t indexCount) noexcept
        -> ZHLN::COM::Result<void> override {
        return next.BuildBufferBLAS(positions, vertexCount, indices, indexCount);
    }

    auto AllocateJoints(uint32_t count) noexcept -> ZHLN::COM::Result<uint32_t> override {
        return next.AllocateJoints(count);
    }
    auto UpdateJointMatrices(uint32_t offset, ZHLN::COM::Span<const ZHLN::Mat4x4> matrices) noexcept
        -> ZHLN::COM::Result<void> override {
        return next.UpdateJointMatrices(offset, matrices);
    }
    auto AllocateMorphDeltas(ZHLN::COM::Span<const float> deltas) noexcept
        -> ZHLN::COM::Result<uint32_t> override {
        return next.AllocateMorphDeltas(deltas);
    }

    auto CreateTextureCube(const ZHLN::COM::ChainInNode* chain) noexcept
        -> ZHLN::COM::Result<ZHLN::TextureID> override {
        return next.CreateTextureCube(chain);
    }
    auto CreateRenderTexture(ZHLN::Extent2D extent) noexcept
        -> ZHLN::COM::Result<ZHLN::TextureID> override {
        return next.CreateRenderTexture(extent);
    }
    auto CreateHDRRenderTexture(ZHLN::Extent2D extent) noexcept
        -> ZHLN::COM::Result<ZHLN::TextureID> override {
        return next.CreateHDRRenderTexture(extent);
    }
    void DestroyRenderTexture(ZHLN::TextureID texture) noexcept override {
        next.DestroyRenderTexture(texture);
    }
    auto SetEnvironmentRadiance(const ZHLN::COM::ChainInNode* chain) noexcept
        -> ZHLN::COM::Result<void> override {
        return next.SetEnvironmentRadiance(chain);
    }
    auto CaptureFrameRaw() noexcept -> ZHLN::COM::Result<ZHLN::COM::ICapturedFrame*> override {
        return next.CaptureFrameRaw();
    }
    auto PacedDeltaTime() const noexcept -> ZHLN::COM::Option<float> override {
        return next.PacedDeltaTime();
    }
};

class NullEngine final: public ZHLN::COM::Implements<NullEngine, ZHLN::COM::IEngine> {
  public:

    auto IsRunning() const noexcept -> bool override {
        return true;
    }
    void ProcessEvents() noexcept override {
    }
    void RequestClose() noexcept override {
    }
    auto Tick(float) noexcept -> ZHLN::COM::Result<void> override {
        return ZHLN::COM::Success;
    }
    void ClearScene() noexcept override {
    }
    auto Logger() noexcept -> ZHLN::COM::ILogger* override {
        return nullptr;
    }
    auto Graphics() noexcept -> ZHLN::COM::IGraphicsDevice* override {
        return nullptr;
    }
    auto Entities() noexcept -> ZHLN::COM::IEntities* override {
        return nullptr;
    }
    auto Simulation() noexcept -> ZHLN::COM::ISimulation* override {
        return nullptr;
    }
    auto Audio() noexcept -> ZHLN::COM::IAudioDevice* override {
        return nullptr;
    }
    auto Assets() noexcept -> ZHLN::COM::IAssetLibrary* override {
        return nullptr;
    }
    auto Actions() noexcept -> ZHLN::COM::IActionContext* override {
        return nullptr;
    }
    auto State() noexcept -> ZHLN::COM::IState* override {
        return nullptr;
    }
    auto Debug() noexcept -> ZHLN::COM::IDebugDraw* override {
        return nullptr;
    }
    void SetMaxFramesPerSecond(uint32_t) noexcept override {
    }
    auto MaxFramesPerSecond() const noexcept -> uint32_t override {
        return 0;
    }
    auto CurrentFrame() const noexcept -> uint64_t override {
        return 0;
    }
    auto DeviceGeneration() const noexcept -> uint64_t override {
        return 0;
    }
    auto RecreateGraphicsDevice() noexcept -> ZHLN::COM::Result<void> override {
        return ZHLN::COM::Success;
    }
    auto AddDeviceLostCallback(void (*)(void*), void*) noexcept -> ZHLN::COM::Result<uint64_t> override {
        return uint64_t {0};
    }
    void RemoveDeviceLostCallback(uint64_t) noexcept override {
    }
    auto PrimaryWindow() const noexcept -> ZHLN::WindowID override {
        return {};
    }
    auto WindowsRaw() const noexcept -> ZHLN::COM::IArrayView<ZHLN::WindowID>* override {
        return ZHLN::COM::MakeEmptyArrayView<ZHLN::WindowID>();
    }
    auto WindowExtent(ZHLN::WindowID) const noexcept -> ZHLN::Extent2D override {
        return {};
    }
    auto IsWindowFocused(ZHLN::WindowID) const noexcept -> bool override {
        return false;
    }
    auto AddWindow(const ZHLN::COM::ChainInNode*) noexcept -> ZHLN::COM::Result<ZHLN::WindowID> override {
        return ZHLN::WindowID {};
    }
    void RemoveWindow(ZHLN::WindowID) noexcept override {
    }
    auto IsWindowRunning(ZHLN::WindowID) const noexcept -> bool override {
        return false;
    }
    void CloseWindow(ZHLN::WindowID) noexcept override {
    }
    void FocusWindow(ZHLN::WindowID) noexcept override {
    }
    void SetCursorMode(ZHLN::WindowID, ZHLN::CursorMode) noexcept override {
    }
    auto GetCursorMode(ZHLN::WindowID) const noexcept -> ZHLN::CursorMode override {
        return ZHLN::CursorMode::System;
    }
    void CaptureMouse(ZHLN::WindowID, bool) noexcept override {
    }
    auto IsMouseCaptured(ZHLN::WindowID) const noexcept -> bool override {
        return false;
    }
    auto SetClipboardText(ZHLN::COM::StringView) noexcept -> ZHLN::COM::Result<void> override {
        return ZHLN::COM::Success;
    }
    auto ClipboardTextRaw() const noexcept -> ZHLN::COM::Result<ZHLN::COM::IArrayView<char>*> override {
        return ZHLN::COM::MakeEmptyArrayView<char>();
    }
    void SetFileDropCallback(ZHLN::WindowID, ZHLN::COM::FileDropCallback, void*) noexcept override {
    }
    auto ReadHostInput(ZHLN::WindowID, bool) noexcept -> ZHLN::COM::HostInputInfo override {
        return ZHLN::COM::HostInputInfo {};
    }
    void SubmitUI(ZHLN::WindowID, const ZHLN::COM::ChainInNode*) noexcept override {
    }

  private:
};

} // namespace

namespace ZHLN::Test {

struct GraphicsRollbackProbe::Impl {
    ForwardingGraphicsProbe probe;
    explicit Impl(COM::IGraphicsDevice& next) noexcept: probe(next) {
    }
};

GraphicsRollbackProbe::GraphicsRollbackProbe(COM::IGraphicsDevice& next):
    _impl(std::make_unique<Impl>(next)) {
}

GraphicsRollbackProbe::~GraphicsRollbackProbe() = default;

auto GraphicsRollbackProbe::Device() noexcept -> COM::IGraphicsDevice& {
    return _impl->probe;
}

void GraphicsRollbackProbe::SetFailMaterial(bool fail) noexcept {
    _impl->probe.failMaterial = fail;
}

auto GraphicsRollbackProbe::CreatedMeshes() const noexcept -> uint32_t {
    return _impl->probe.createdMeshes;
}

auto GraphicsRollbackProbe::DestroyedMeshes() const noexcept -> uint32_t {
    return _impl->probe.destroyedMeshes;
}

auto GraphicsRollbackProbe::CreatedTextures() const noexcept -> uint32_t {
    return _impl->probe.createdTextures;
}

auto GraphicsRollbackProbe::UnloadedTextures() const noexcept -> uint32_t {
    return _impl->probe.unloadedTextures;
}

} // namespace ZHLN::Test

namespace ZHLN::Test::Scene {

auto CreateHostEngine(const EngineConfig& cfg) -> std::expected<HostEngine, ZHLN::Test::TestFailure> {
    auto assets = Host::HostAssets::Create();
    if (!assets) {
        return std::unexpected(COM::Error::AllocationFailed);
    }
    auto engine = COM::CreateEngine(cfg);
    if (!engine) {
        return std::unexpected(engine.error());
    }
    return HostEngine {.assets = std::move(assets), .engine = std::move(*engine)};
}

auto CreateHostEngine(
    std::string_view appName,
    uint32_t         width,
    uint32_t         height,
    ValidationMode   validationMode,
    LogLevel         logLevel
) -> std::expected<HostEngine, ZHLN::Test::TestFailure> {
    auto assets = Host::HostAssets::Create();
    if (!assets) {
        return std::unexpected(COM::Error::AllocationFailed);
    }
    auto engine = COM::CreateEngine(
        COM::InChain(
            COM::AppConfig {.appName = String64(appName), .logLevel = logLevel},
            COM::WindowConfig {.width = width, .height = height, .vsync = false, .headless = true},
            COM::RenderConfig {.validationMode = validationMode}
        )
    );
    if (!engine) {
        return std::unexpected(engine.error());
    }
    return HostEngine {.assets = std::move(assets), .engine = std::move(*engine)};
}

auto CreateHeadlessEngine(const EngineConfig& cfg) -> std::expected<COM::Ref<COM::IEngine>, ZHLN::Test::TestFailure> {
    return COM::CreateEngine(cfg);
}

auto CreateHeadlessEngine(
    std::string_view appName,
    uint32_t         width,
    uint32_t         height,
    ValidationMode   validationMode,
    LogLevel         logLevel
) -> std::expected<COM::Ref<COM::IEngine>, ZHLN::Test::TestFailure> {
    return COM::CreateEngine(
        COM::InChain(
            COM::AppConfig {.appName = String64(appName), .logLevel = logLevel},
            COM::WindowConfig {.width = width, .height = height, .vsync = false, .headless = true},
            COM::RenderConfig {.validationMode = validationMode}
        )
    );
}

auto CreateLogicWorld() -> std::expected<COM::Ref<COM::ILogicWorld>, ZHLN::Test::TestFailure> {
    return COM::CreateLogicWorld();
}

auto MakeNullEngine() -> COM::Ref<COM::IEngine> {
    return COM::Ref<COM::IEngine>::Adopt(new NullEngine());
}

void ResetScene(COM::IEngine& engine) {
    engine.ClearScene();
    engine.Graphics()->ApplySettings(GraphicsSettings {});
    auto&      camReg    = *engine.Entities();
    const auto camEntity = camReg.SingletonEntity<Components::MainCameraTagComponent>();
    if (camEntity) {
        camReg.Patch<Components::CameraComponent>(*camEntity, [](Components::CameraComponent& c) {
            c.camera = Camera {};
        });
    }
    const auto primary = engine.PrimaryWindow();
    engine.SubmitUI(primary, COM::UISubmitInfo {});
    engine.SetCursorMode(primary, CursorMode::System);
    engine.CaptureMouse(primary, false);
}

void SetAntialiasing(COM::IEngine& engine, AAMode mode) {
    COM::IGraphicsDevice* graphics = engine.Graphics();
    if (graphics == nullptr) {
        return;
    }
    GraphicsSettings gfx  = graphics->Settings();
    gfx.antiAliasing.mode = mode;
    graphics->ApplySettings(gfx);
    graphics->SetAntiAliasing(mode);
}

void DisableAA(COM::IEngine& engine) {
    SetAntialiasing(engine, AAMode::None);
}

namespace {
// The one place a GraphicsSettings field name is spelled. Both directions go
// through it, so a renamed or retuned settings field edits this block and no
// suite: CaptureOf reads a value, the assignments in ApplyCaptureSettings write
// one back.
auto CaptureOf(const GraphicsSettings& gfx) -> CaptureSettings {
    return CaptureSettings {
        .antialiasing           = gfx.antiAliasing.mode != AAMode::None,
        .fullBright             = gfx.environment.fullBright != 0,
        .screenSpaceReflections = gfx.post.enableSSR != 0,
        .rayTracedReflections   = gfx.rayTracing.enableReflections,
        .rayTracedShadows       = gfx.rayTracing.enableShadows,
        .postMode               = gfx.post.mode,
        .exposure               = gfx.post.exposure,
        .ambientExposure        = gfx.environment.ambientExposure,
        .tonemapper             = gfx.post.tonemapper,
        .vignetteIntensity      = gfx.post.vignetteIntensity,
        .vignettePower          = gfx.post.vignettePower,
        .glowIntensity          = gfx.post.glowIntensity,
        .bloomStrength          = gfx.post.bloomStrength,
        .giIntensity            = gfx.post.giIntensity,
        .giSamples              = gfx.post.giSamples,
        .aoRadius               = gfx.post.aoRadius,
        .aoBias                 = gfx.post.aoBias,
        .aoPower                = gfx.post.aoPower,
        .shadowWidth            = gfx.shadows.width,
        .shadowSunSize          = gfx.shadows.sunSize,
        .shadowResolution       = gfx.shadows.resolution,
        .skyZenith              = gfx.environment.skyZenith,
        .skyHorizon             = gfx.environment.skyHorizon,
        .skyGround              = gfx.environment.skyGround,
    };
}

auto CameraOf(const Components::CameraComponent& camera) -> CameraSetup {
    return CameraSetup {
        .position     = camera.camera.position,
        .yawDegrees   = camera.camera.yaw.value,
        .pitchDegrees = camera.camera.pitch.value,
        .fovDegrees   = camera.camera.fov.value,
    };
}

// The same for lights. SetupFrom reads one, WriteInto writes one back, and the
// two switches translate the recipe's own classification. Both directions go
// through this block, so a renamed or reshaped light field edits it and no
// suite -- and the degrees/radians split lives here rather than at 30 call
// sites.
auto LightTypeOf(LightKind kind) -> LightType {
    switch (kind) {
        case LightKind::Sun:
            return LightType::Sun;
        case LightKind::Directional:
            return LightType::Directional;
        case LightKind::Point:
            return LightType::Point;
        case LightKind::Spot:
            return LightType::Spot;
        case LightKind::Area:
            return LightType::Area;
    }
    return LightType::Point;
}

auto LightKindOf(LightType type) -> LightKind {
    switch (type) {
        case LightType::Sun:
            return LightKind::Sun;
        case LightType::Directional:
            return LightKind::Directional;
        case LightType::Point:
            return LightKind::Point;
        case LightType::Spot:
            return LightKind::Spot;
        case LightType::Area:
            return LightKind::Area;
    }
    return LightKind::Point;
}

// `points` and `baked` are deliberately absent: nothing a suite authors sets
// them, and writing a whole component would reset what the map compiler owns.
void WriteInto(Components::LightComponent& target, const LightSetup& light) {
    target.type             = LightTypeOf(light.kind);
    target.color            = light.color;
    target.intensity        = light.intensity;
    target.radius           = light.radius;
    target.direction        = light.direction.Normalized();
    target.range            = light.range;
    target.twoSided         = light.twoSided ? 1u : 0u;
    target.castsShadow      = light.castsShadow;
    target.innerConeRadians = DegF {light.innerConeDegrees}.ToRadians().value;
    target.outerConeRadians = DegF {light.outerConeDegrees}.ToRadians().value;
    target.pinned           = light.pinned;
}

auto LightComponentOf(const LightSetup& light) -> Components::LightComponent {
    Components::LightComponent component {};
    WriteInto(component, light);
    return component;
}

auto SetupFrom(const Components::TransformComponent& transform, const Components::LightComponent& light) -> LightSetup {
    return LightSetup {
        .kind             = LightKindOf(light.type),
        .position         = transform.position,
        .rotation         = transform.rotation,
        .direction        = light.direction,
        .color            = light.color,
        .intensity        = light.intensity,
        .range            = light.range,
        .radius           = light.radius,
        .castsShadow      = light.castsShadow,
        .pinned           = light.pinned,
        .twoSided         = light.twoSided != 0,
        .innerConeDegrees = RadF {light.innerConeRadians}.ToDegrees().value,
        .outerConeDegrees = RadF {light.outerConeRadians}.ToDegrees().value,
    };
}
} // namespace

auto DefaultCaptureSettings() -> CaptureSettings {
    // Read from the engine instead of restating it: a suite that wants a known
    // starting point gets whatever a fresh GraphicsSettings holds, so retuning a
    // default retunes every absolute-pixel suite with it and nothing here drifts.
    return CaptureOf(GraphicsSettings {});
}

auto CaptureSettingsOf(COM::IEngine& engine) -> CaptureSettings {
    COM::IGraphicsDevice* graphics = engine.Graphics();
    return graphics == nullptr ? DefaultCaptureSettings() : CaptureOf(graphics->Settings());
}

auto CameraSetupOf(COM::IEntities& entities) -> CameraSetup {
    const auto* camera = entities.GetSingleton<Components::CameraComponent>();
    // A world without the singleton still answers with the camera the engine
    // would have built, so a patch never carries zeroes a suite did not ask for.
    return camera == nullptr ? CameraOf(Components::CameraComponent {}) : CameraOf(*camera);
}

auto CameraSetupOf(COM::IEngine& engine) -> CameraSetup {
    COM::IEntities* entities = engine.Entities();
    return entities == nullptr ? CameraOf(Components::CameraComponent {}) : CameraSetupOf(*entities);
}

auto ApplyCaptureSettings(COM::IEngine& engine, const CaptureSettings& settings) -> bool {
    COM::IGraphicsDevice* graphics = engine.Graphics();
    if (graphics == nullptr) {
        return false;
    }

    // AA rides on its own setter pair, not on PatchSettings: the engine dedupes
    // it against the swapchain, and a settings-only write would not rebuild the
    // history buffers the temporal passes read. PatchCaptureSettings always
    // hands over the whole value, so "unchanged" is the common case and is
    // written only when it differs -- otherwise every patch would reset TAA
    // history.
    const bool liveAA = graphics->Settings().antiAliasing.mode != AAMode::None;
    if (settings.antialiasing != liveAA) {
        SetAntialiasing(engine, settings.antialiasing ? AAMode::SMAA : AAMode::None);
    }

    graphics->PatchSettings([&settings](auto& gfx) {
        gfx.post.mode                    = settings.postMode;
        gfx.post.enableSSR               = settings.screenSpaceReflections ? 1 : 0;
        gfx.post.exposure                = settings.exposure;
        gfx.post.tonemapper              = settings.tonemapper;
        gfx.post.vignetteIntensity       = settings.vignetteIntensity;
        gfx.post.vignettePower           = settings.vignettePower;
        gfx.post.glowIntensity           = settings.glowIntensity;
        gfx.post.bloomStrength           = settings.bloomStrength;
        gfx.post.giIntensity             = settings.giIntensity;
        gfx.post.giSamples               = settings.giSamples;
        gfx.post.aoRadius                = settings.aoRadius;
        gfx.post.aoBias                  = settings.aoBias;
        gfx.post.aoPower                 = settings.aoPower;
        gfx.shadows.width                = settings.shadowWidth;
        gfx.shadows.sunSize              = settings.shadowSunSize;
        gfx.shadows.resolution           = settings.shadowResolution;
        gfx.environment.fullBright       = settings.fullBright ? 1 : 0;
        gfx.environment.ambientExposure  = settings.ambientExposure;
        gfx.environment.skyZenith        = settings.skyZenith;
        gfx.environment.skyHorizon       = settings.skyHorizon;
        gfx.environment.skyGround        = settings.skyGround;
        gfx.rayTracing.enableReflections = settings.rayTracedReflections;
        gfx.rayTracing.enableShadows     = settings.rayTracedShadows;
    });
    return true;
}

auto PlaceCamera(COM::IEngine& engine, const CameraSetup& camera) -> bool {
    COM::IEntities* entities = engine.Entities();
    if (entities == nullptr) {
        return false;
    }
    return PlaceCamera(*entities, camera);
}

auto PlaceCamera(COM::IEntities& entities, const CameraSetup& camera) -> bool {
    return entities.PatchSingleton<Components::CameraComponent>([&camera](auto& cameraComponent) {
        cameraComponent.camera.position = camera.position;
        cameraComponent.camera.yaw      = DegF {camera.yawDegrees};
        cameraComponent.camera.pitch    = DegF {camera.pitchDegrees};
        cameraComponent.camera.fov      = DegF {camera.fovDegrees};
    });
}

auto AddLight(COM::IEntities& entities, const LightSetup& light) -> Entity {
    return entities.Spawn(
        Components::TransformComponent {.position = light.position, .rotation = light.rotation},
        LightComponentOf(light)
    );
}

auto AddLight(COM::IEngine& engine, const LightSetup& light) -> Entity {
    COM::IEntities* entities = engine.Entities();
    if (entities == nullptr) {
        return {};
    }
    return AddLight(*entities, light);
}

auto LightOf(COM::IEntities& entities, Entity entity) -> std::optional<LightSetup> {
    const Components::LightComponent* light = entities.Get<Components::LightComponent>(entity);
    if (light == nullptr) {
        return std::nullopt;
    }
    const Components::TransformComponent* transform = entities.Get<Components::TransformComponent>(entity);
    if (transform == nullptr) {
        Components::TransformComponent standalone {};
        return SetupFrom(standalone, *light);
    }
    return SetupFrom(*transform, *light);
}

auto PlaceLight(COM::IEntities& entities, Entity entity, const LightSetup& light) -> bool {
    const bool placed = entities.Patch<Components::TransformComponent>(entity, [&light](auto& transform) {
        transform.position = light.position;
        transform.rotation = light.rotation;
    });
    const bool lit = entities.Patch<Components::LightComponent>(entity, [&light](auto& component) {
        WriteInto(component, light);
    });
    return placed && lit;
}

auto LightEntities(COM::IEntities& entities) -> std::vector<Entity> {
    return entities.EntitiesWith<Components::LightComponent>();
}

auto AddSun(COM::IEngine& engine, const SunSetup& sun) -> Entity {
    LightSetup light {};
    light.kind      = LightKind::Sun;
    light.position  = sun.position;
    light.rotation  = Quat::FromEulerDegrees({{sun.rotationDegrees.x, sun.rotationDegrees.y, sun.rotationDegrees.z}});
    light.direction = sun.direction;
    light.color     = sun.color;
    light.intensity = sun.intensity;
    return AddLight(engine, light);
}

auto AddPointLight(COM::IEngine& engine, const PointLightSetup& light) -> Entity {
    LightSetup setup {};
    setup.kind        = LightKind::Point;
    setup.position    = light.position;
    setup.color       = light.color;
    setup.intensity   = light.intensity;
    setup.range       = light.range;
    setup.castsShadow = light.castsShadow;
    return AddLight(engine, setup);
}

// --- Caller-side composition -------------------------------------------------
//
// IAssetLibrary spawns nothing any more, so a fixture that wants a box builds the
// box's streams, uploads them and composes the entity -- ZHLN::SceneSpawn is that
// sequence written once, header-only, for the callers that want it.
namespace {

auto SpawnOptions(Physics::Pose pose, DrawFlags flags, float cullRadius = -1.0f) -> SceneSpawn::MeshOptions {
    return SceneSpawn::MeshOptions {.pose = pose, .flags = flags, .cullRadius = cullRadius};
}

auto DefaultMaterial() -> COM::MaterialConfig {
    return COM::MaterialConfig::Basic();
}

} // namespace

auto AddFloor(COM::IEngine& engine, float extent, FVec4 color) -> Entity {
    auto ctx = SceneSpawn::CtxOf(engine);
    return SceneSpawn::Visual(
        ctx, GeometryPrimitives::MakePlane(extent),
        SpawnOptions({}, DrawFlags::None), COM::MaterialConfig::Basic(color)
    );
}

auto AddFloor(
    COM::IEngine& engine,
    float         extent,
    FVec4         color,
    MaterialID    material,
    DVec3         position,
    Quat          rotation
) -> Entity {
    // An explicit material ID wins over the colour: the caller named the
    // material, and a tint on top of it would be a second source of truth.
    (void)color;
    auto ctx = SceneSpawn::CtxOf(engine);
    return SceneSpawn::Visual(
        ctx, GeometryPrimitives::MakePlane(extent),
        SpawnOptions({.position = position, .rotation = rotation}, DrawFlags::None), material
    );
}

auto AddFloor(
    COM::IEngine& engine,
    float         extent,
    FVec4         color,
    float         roughness,
    float         metallic
) -> Entity {
    auto ctx = SceneSpawn::CtxOf(engine);
    return SceneSpawn::Visual(
        ctx, GeometryPrimitives::MakePlane(extent),
        SpawnOptions({}, DrawFlags::None), COM::MaterialConfig::Basic(color, roughness, metallic)
    );
}

auto AddPlane(
    COM::IEngine& engine,
    float         extent,
    FVec4         color,
    DVec3         position,
    Quat          rotation,
    float         roughness,
    float         metallic,
    DrawFlags     flags,
    FVec3         scale
) -> Entity {
    auto ctx = SceneSpawn::CtxOf(engine);
    return SceneSpawn::Visual(
        ctx, GeometryPrimitives::MakePlane(extent),
        SpawnOptions({.position = position, .rotation = rotation, .scale = scale}, flags),
        COM::MaterialConfig::Basic(color, roughness, metallic)
    );
}

auto AddStaticFloor(COM::IEngine& engine, float extent, FVec4 color) -> Entity {
    auto ctx = SceneSpawn::CtxOf(engine);
    return SceneSpawn::Static(
        ctx, GeometryPrimitives::MakePlane(extent), Physics::Plane {},
        SpawnOptions({}, DrawFlags::None), COM::MaterialConfig::Basic(color)
    );
}

auto AddBox(
    COM::IEngine& engine,
    FVec3         halfExtents,
    DVec3         position,
    Quat          rotation,
    DrawFlags     flags
) -> Entity {
    auto ctx = SceneSpawn::CtxOf(engine);
    return SceneSpawn::Visual(
        ctx, GeometryPrimitives::MakeBox(halfExtents),
        SpawnOptions({.position = position, .rotation = rotation}, flags), DefaultMaterial()
    );
}

auto AddBox(
    COM::IEngine& engine,
    FVec3         halfExtents,
    DVec3         position,
    MaterialID    material,
    Quat          rotation,
    DrawFlags     flags
) -> Entity {
    auto ctx = SceneSpawn::CtxOf(engine);
    return SceneSpawn::Visual(
        ctx, GeometryPrimitives::MakeBox(halfExtents),
        SpawnOptions({.position = position, .rotation = rotation}, flags), material
    );
}

auto AddBox(
    COM::IEngine&              engine,
    FVec3                      halfExtents,
    DVec3                      position,
    const COM::MaterialConfig& material,
    Quat                       rotation,
    DrawFlags                  flags
) -> Entity {
    auto ctx = SceneSpawn::CtxOf(engine);
    return SceneSpawn::Visual(
        ctx, GeometryPrimitives::MakeBox(halfExtents),
        SpawnOptions({.position = position, .rotation = rotation}, flags), material
    );
}

auto AddColoredBox(
    COM::IEngine& engine,
    FVec3         halfExtents,
    DVec3         position,
    FVec4         color,
    float         roughness,
    float         metallic,
    Quat          rotation,
    DrawFlags     flags
) -> Entity {
    auto ctx = SceneSpawn::CtxOf(engine);
    return SceneSpawn::Visual(
        ctx, GeometryPrimitives::MakeBox(halfExtents),
        SpawnOptions({.position = position, .rotation = rotation}, flags),
        COM::MaterialConfig::Basic(color, roughness, metallic)
    );
}

auto AddStaticBox(
    COM::IEngine& engine,
    FVec3         halfExtents,
    DVec3         position,
    FVec4         color,
    Quat          rotation
) -> Entity {
    auto ctx = SceneSpawn::CtxOf(engine);
    return SceneSpawn::Static(
        ctx, GeometryPrimitives::MakeBox(halfExtents), Physics::Box {halfExtents},
        SpawnOptions({.position = position, .rotation = rotation}, DrawFlags::None),
        COM::MaterialConfig::Basic(color)
    );
}

auto AddDynamicBox(
    COM::IEngine& engine,
    FVec3         halfExtents,
    DVec3         position,
    Quat          rotation
) -> Entity {
    auto ctx = SceneSpawn::CtxOf(engine);
    return SceneSpawn::Dynamic(
        ctx, GeometryPrimitives::MakeBox(halfExtents), Physics::Box {halfExtents},
        SpawnOptions({.position = position, .rotation = rotation}, DrawFlags::None), DefaultMaterial()
    );
}

auto AddSphere(
    COM::IEngine& engine,
    float         radius,
    DVec3         position,
    DrawFlags     flags
) -> Entity {
    auto ctx = SceneSpawn::CtxOf(engine);
    return SceneSpawn::Visual(
        ctx, GeometryPrimitives::MakeSphere(radius),
        SpawnOptions({.position = position}, flags), DefaultMaterial()
    );
}

auto AddSphere(
    COM::IEngine& engine,
    float         radius,
    DVec3         position,
    MaterialID    material,
    DrawFlags     flags
) -> Entity {
    auto ctx = SceneSpawn::CtxOf(engine);
    return SceneSpawn::Visual(
        ctx, GeometryPrimitives::MakeSphere(radius),
        SpawnOptions({.position = position}, flags), material
    );
}

auto AddSphere(
    COM::IEngine&              engine,
    float                      radius,
    DVec3                      position,
    const COM::MaterialConfig& material,
    DrawFlags                  flags
) -> Entity {
    auto ctx = SceneSpawn::CtxOf(engine);
    return SceneSpawn::Visual(
        ctx, GeometryPrimitives::MakeSphere(radius),
        SpawnOptions({.position = position}, flags), material
    );
}

auto SpawnPrefab(
    COM::IAssetLibrary&   assets,
    uint64_t              hash,
    COM::PrefabSpawnFlags flags
) -> std::vector<Entity> {
    return assets.Instantiate(hash, flags);
}

auto SpawnPrefab(
    COM::IEngine&         engine,
    uint64_t              hash,
    COM::PrefabSpawnFlags flags
) -> std::vector<Entity> {
    return SpawnPrefab(*engine.Assets(), hash, flags);
}

auto SpawnPrefabAt(
    COM::IEngine&         engine,
    uint64_t              hash,
    DVec3                 position,
    MaterialID            material,
    COM::PrefabSpawnFlags flags
) -> std::vector<Entity> {
    return material.IsValid()
               ? engine.Assets()->Instantiate(hash, Physics::Pose {.position = position}, flags, material)
               : engine.Assets()->Instantiate(hash, Physics::Pose {.position = position}, flags);
}

auto SpawnStaticPrefab(
    COM::IAssetLibrary&   assets,
    uint64_t              hash,
    DVec3                 position,
    COM::PrefabSpawnFlags flags
) -> std::vector<Entity> {
    return assets.InstantiateStatic(hash, Physics::Pose {.position = position}, flags);
}

auto MakeMat(COM::IGraphicsDevice& gfx, const COM::MaterialConfig& config) -> MaterialID {
    return gfx.CreateMaterial(config).ValueOr(MaterialID {});
}

auto MakeMat(COM::IEngine& engine, const COM::MaterialConfig& config) -> MaterialID {
    return MakeMat(*engine.Graphics(), config);
}

auto MakeMat(
    COM::IGraphicsDevice& gfx,
    FVec4                 baseColor,
    float                 roughness,
    float                 metallic,
    FVec3                 emissive
) -> MaterialID {
    return gfx.CreateMaterial(COM::MaterialConfig {
                                  .baseColor = baseColor,
                                  .emissive  = emissive,
                                  .metallic  = metallic,
                                  .roughness = roughness,
                              })
        .ValueOr(MaterialID {});
}

auto MakeMat(
    COM::IEngine& engine,
    FVec4         baseColor,
    float         roughness,
    float         metallic,
    FVec3         emissive
) -> MaterialID {
    return MakeMat(*engine.Graphics(), baseColor, roughness, metallic, emissive);
}

auto MakeMat(
    COM::IGraphicsDevice&                gfx,
    const COM::MaterialConfig&           config,
    const COM::MaterialTransmissionDesc& transmission
) -> MaterialID {
    return gfx.CreateMaterial(config, transmission).ValueOr(MaterialID {});
}

auto MakeMat(
    COM::IGraphicsDevice&              gfx,
    const COM::MaterialConfig&         config,
    const COM::MaterialAnisotropyDesc& anisotropy
) -> MaterialID {
    return gfx.CreateMaterial(config, anisotropy).ValueOr(MaterialID {});
}

auto RegisterMat(
    COM::IGraphicsDevice&                       gfx,
    MaterialID                                  id,
    const COM::MaterialConfig&                  config,
    std::span<const COM::MaterialSlotTransform> transforms
) -> bool {
    if (!transforms.empty()) {
        return gfx.RegisterMaterial(
                      id,
                      config,
                      COM::MaterialTransformOverrides {
                          .transforms = COM::Span<const COM::MaterialSlotTransform>(transforms.data(), transforms.size()),
                      }
                  )
            .HasValue();
    }
    return gfx.RegisterMaterial(id, config).HasValue();
}

auto MakeTex(
    COM::IGraphicsDevice&      gfx,
    Extent2D                   extent,
    std::span<const std::byte> rgba8,
    bool                       isSRGB,
    bool                       generateMips
) -> TextureID {
    return gfx.CreateTexture(extent, rgba8, isSRGB, generateMips).ValueOr(TextureID {});
}

auto MakeTex(
    COM::IGraphicsDevice&    gfx,
    Extent2D                 extent,
    std::span<const uint8_t> rgba8,
    bool                     isSRGB,
    bool                     generateMips
) -> TextureID {
    return gfx.CreateTexture(extent, rgba8, isSRGB, generateMips).ValueOr(TextureID {});
}

auto MakeTex(
    COM::IGraphicsDevice&     gfx,
    Extent2D                  extent,
    std::span<const uint32_t> rgba8,
    bool                      isSRGB,
    bool                      generateMips
) -> TextureID {
    return gfx.CreateTexture(extent, rgba8, isSRGB, generateMips).ValueOr(TextureID {});
}

auto MakeNamedTex(
    COM::IGraphicsDevice&      gfx,
    std::string_view           name,
    Extent2D                   extent,
    std::span<const std::byte> rgba8,
    bool                       isSRGB,
    bool                       generateMips
) -> TextureID {
    return gfx.CreateNamedTexture(name, extent, rgba8, isSRGB, generateMips).ValueOr(TextureID {});
}

auto MakeNamedTex(
    COM::IGraphicsDevice&    gfx,
    std::string_view         name,
    Extent2D                 extent,
    std::span<const uint8_t> rgba8,
    bool                     isSRGB,
    bool                     generateMips
) -> TextureID {
    return gfx.CreateNamedTexture(name, extent, rgba8, isSRGB, generateMips).ValueOr(TextureID {});
}

auto MakeNamedTex(
    COM::IGraphicsDevice&     gfx,
    std::string_view          name,
    Extent2D                  extent,
    std::span<const uint32_t> rgba8,
    bool                      isSRGB,
    bool                      generateMips
) -> TextureID {
    return gfx.CreateNamedTexture(name, extent, rgba8, isSRGB, generateMips).ValueOr(TextureID {});
}

auto MakeCubeTex(
    COM::IGraphicsDevice&                          gfx,
    std::span<const std::span<const std::byte>, 6> faces,
    uint32_t                                       side
) -> TextureID {
    COM::TextureCubeCreateInfo info {.faceSize = side};
    for (size_t i = 0; i < 6; ++i) {
        info.faces[i] = COM::Span<const std::byte>(faces[i].data(), faces[i].size());
    }
    return gfx.CreateTextureCube(COM::InChain(info)).ValueOr(TextureID {});
}

auto MakeRenderTex(COM::IGraphicsDevice& gfx, Extent2D extent, bool hdr) -> TextureID {
    return (hdr ? gfx.CreateHDRRenderTexture(extent) : gfx.CreateRenderTexture(extent)).ValueOr(TextureID {});
}

auto UploadIndexedMesh(
    COM::IGraphicsDevice&               gfx,
    std::span<const VertexPosition>     positions,
    std::span<const uint32_t>           indices,
    std::span<const VertexTangentFrame> tangentFrames,
    std::span<const VertexSurface>      surfaces,
    bool                                buildBLAS
) -> MeshBuffers {
    return MeshUpload::Upload(
        gfx, MeshUpload::Streams::Indexed32(positions, indices, tangentFrames, surfaces), MeshUpload::Options {.buildBLAS = buildBLAS}
    );
}

// The three shape uploads a suite borrows: the geometry comes from the CPU
// generator, the device only sees streams.
auto MakeBoxMesh(COM::IGraphicsDevice& gfx, FVec3 halfExtents, bool buildBLAS) -> MeshBuffers {
    return SceneSpawn::Upload(SceneSpawn::Ctx {.graphics = &gfx}, GeometryPrimitives::MakeBox(halfExtents), buildBLAS);
}

auto MakePlaneMesh(COM::IGraphicsDevice& gfx, float extent, bool buildBLAS) -> MeshBuffers {
    return SceneSpawn::Upload(SceneSpawn::Ctx {.graphics = &gfx}, GeometryPrimitives::MakePlane(extent), buildBLAS);
}

auto MakeConeMesh(COM::IGraphicsDevice& gfx, float radius, float height, bool buildBLAS) -> MeshBuffers {
    return SceneSpawn::Upload(SceneSpawn::Ctx {.graphics = &gfx}, GeometryPrimitives::MakeCone(radius, height), buildBLAS);
}

auto AllocBuffer(
    COM::IGraphicsDevice& gfx,
    BufferUsage           usage,
    size_t                byteSize,
    uint32_t              elementStride
) -> BufferID {
    return gfx.AllocateBuffer(usage, byteSize, elementStride).ValueOr(BufferID {});
}

auto MakeBuffer(
    COM::IGraphicsDevice&      gfx,
    BufferUsage                usage,
    std::span<const std::byte> initialData,
    uint32_t                   elementStride
) -> BufferID {
    return gfx.CreateBuffer(
                  usage,
                  COM::Span<const std::byte>(initialData.data(), initialData.size()),
                  elementStride
              )
        .ValueOr(BufferID {});
}

auto UploadMesh(
    COM::IGraphicsDevice&         gfx,
    const MeshUpload::Streams&    streams,
    bool                          buildBLAS
) -> MeshBuffers {
    return MeshUpload::Upload(gfx, streams, MeshUpload::Options {.buildBLAS = buildBLAS});
}

auto AddStaticBoxBody(
    COM::ISimulation& sim,
    FVec3             halfExtents,
    DVec3             position,
    Quat              rotation
) -> Physics::StaticBodyID {
    return sim.CreateStaticBody(
                  Physics::Box {halfExtents},
                  Physics::Pose {.position = position, .rotation = rotation}
              )
        .ValueOr(Physics::StaticBodyID {});
}

auto AddStaticMeshBody(
    COM::ISimulation& sim,
    CollisionAssetID  meshAsset,
    DVec3             position,
    Quat              rotation
) -> Physics::StaticBodyID {
    return sim.CreateStaticBody(
                  Physics::MeshAsset {.id = meshAsset},
                  Physics::Pose {.position = position, .rotation = rotation}
              )
        .ValueOr(Physics::StaticBodyID {});
}

auto AddKinematicBoxBody(
    COM::ISimulation& sim,
    FVec3             halfExtents,
    DVec3             position,
    Quat              rotation
) -> Physics::KinematicBodyID {
    return sim.CreateKinematicBody(
                  Physics::Box {halfExtents},
                  Physics::Pose {.position = position, .rotation = rotation}
              )
        .ValueOr(Physics::KinematicBodyID {});
}

auto AddDynamicBoxBody(
    COM::ISimulation& sim,
    FVec3             halfExtents,
    DVec3             position,
    Quat              rotation
) -> Physics::DynamicBodyID {
    return sim.CreateDynamicBody(
                  Physics::Box {halfExtents},
                  Physics::Pose {.position = position, .rotation = rotation}
              )
        .ValueOr(Physics::DynamicBodyID {});
}

auto AddCharacter(
    COM::ISimulation& sim,
    DVec3             position
) -> Physics::CharacterID {
    return sim.CreateCharacter(position).ValueOr(Physics::CharacterID {});
}

} // namespace ZHLN::Test::Scene
