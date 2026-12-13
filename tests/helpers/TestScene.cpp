// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "helpers/TestScene.hpp"

#include <Assets/AssetLibrary.hpp>
#include <Assets/SceneResourceCache.hpp>
#include <Assets/TextureCache.hpp>
#include <Zahlen/COM/EngineFactory.hpp>
#include <Zahlen/COM/GraphicsTypes.hpp>
#include <Zahlen/COM/HostTypes.hpp>
#include <Zahlen/COM/IAssetLibrary.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/IWindowHost.hpp>
#include <Zahlen/COM/IServiceRegistry.hpp>
#include <Zahlen/COM/ISimulation.hpp>
#include <Zahlen/COM/ILogger.hpp>
#include <Zahlen/COM/LogicWorldFactory.hpp>
#include <Zahlen/Log.hpp>
#include <Zahlen/Core/COM/ArrayView.hpp>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Core/COM/Contract.hpp>
#include <Zahlen/Core/COM/IObject.hpp>
#include <Zahlen/Core/COM/Types.hpp>
#include <Zahlen/Core/LogLevel.hpp>
#include <Zahlen/Core/String.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/COM/ISceneResourceCache.hpp>
#include <Zahlen/Render/RenderComponents.hpp>
#include <App/HostAssets.hpp>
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

class ForwardingGraphicsProbe final: public ZHLN::IGraphicsDevice {
  public:
    using ZHLN::IGraphicsDevice::CreateBuffer;
    using ZHLN::IGraphicsDevice::CreateRenderTexture;
    using ZHLN::IGraphicsDevice::CreateTexture;
    using ZHLN::IGraphicsDevice::CreateTextureCube;
    using ZHLN::IGraphicsDevice::SetEnvironmentRadiance;
    using ZHLN::IGraphicsDevice::UpdateBuffer;

    ZHLN::IGraphicsDevice& next;
    bool                        failMaterial     = false;
    // A mesh is a buffer set now, so track every created and destroyed GPU buffer
    // to verify exact symmetric cleanup across vertex, index, and meshlet streams.
    uint32_t                    createdMeshes    = 0;
    uint32_t                    destroyedMeshes  = 0;
    uint32_t                    createdTextures  = 0;
    uint32_t                    unloadedTextures = 0;

    explicit ForwardingGraphicsProbe(ZHLN::IGraphicsDevice& target) noexcept: next(target) {
    }

    auto AddRef() noexcept -> uint32_t override {
        return 1;
    }
    auto Release() noexcept -> uint32_t override {
        return 1;
    }
    auto QueryInterface(ZHLN::COM::InterfaceID iid) noexcept -> void* override {
        if (iid == ZHLN::COM::InterfaceIdOf<ZHLN::ISimulation>()) {
            return nullptr;
        }
        return next.QueryInterface(iid);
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
    auto GetDeviceInfo() const noexcept -> ZHLN::GraphicsDeviceInfo override {
        return next.GetDeviceInfo();
    }
    auto DeviceGeneration() const noexcept -> uint64_t override {
        return next.DeviceGeneration();
    }
    auto RecreateGraphicsDevice() noexcept -> ZHLN::COM::Result<void> override {
        return next.RecreateGraphicsDevice();
    }
    auto AddDeviceLostCallback(void (*callback)(void*), void* userdata) noexcept
        -> ZHLN::COM::Result<uint64_t> override {
        return next.AddDeviceLostCallback(callback, userdata);
    }
    void RemoveDeviceLostCallback(uint64_t token) noexcept override {
        next.RemoveDeviceLostCallback(token);
    }
    void ApplySettings(ZHLN::COM::Span<const ZHLN::SettingEntry> entries) noexcept override {
        next.ApplySettings(entries);
    }
    auto GetSetting(uint64_t keyHash) const noexcept -> ZHLN::COM::Option<ZHLN::SettingEntry> override {
        return next.GetSetting(keyHash);
    }
    auto ReadSettingsSnapshot() const noexcept -> ZHLN::COM::IArrayView<ZHLN::SettingEntry>* override {
        return next.ReadSettingsSnapshot();
    }

    auto ReadPipelineBinaryData() const noexcept -> ZHLN::COM::Result<ZHLN::COM::IArrayView<uint8_t>*> override {
        return next.ReadPipelineBinaryData();
    }

    auto AllocateBuffer(ZHLN::BufferUsage usage, size_t byteSize, uint32_t stride) noexcept
        -> ZHLN::COM::Result<ZHLN::BufferID> override {
        const auto allocated = next.AllocateBuffer(usage, byteSize, stride);
        if (allocated.HasValue())
            ++createdMeshes;
        return allocated;
    }
    auto CreateBuffer(
        ZHLN::BufferUsage                 usage,
        ZHLN::COM::Span<const std::byte>  initialData,
        uint32_t                          stride
    ) noexcept -> ZHLN::COM::Result<ZHLN::BufferID> override {
        const auto created = next.CreateBuffer(usage, initialData, stride);
        if (created.HasValue())
            ++createdMeshes;
        return created;
    }
    auto CreateMeshletBuffer(ZHLN::COM::Span<const ZHLN::Render::Meshlet> meshlets) noexcept
        -> ZHLN::COM::Result<ZHLN::BufferID> override {
        const auto created = next.CreateMeshletBuffer(meshlets);
        if (created.HasValue())
            ++createdMeshes;
        return created;
    }
    void DestroyBuffer(ZHLN::BufferID handle) noexcept override {
        if (handle.IsValid())
            ++destroyedMeshes;
        next.DestroyBuffer(handle);
    }
    auto UpdateBuffer(ZHLN::BufferID handle, ZHLN::COM::Span<const std::byte> data) noexcept
        -> ZHLN::COM::Result<void> override {
        return next.UpdateBuffer(handle, data);
    }

    auto CreateTexture(const ZHLN::COM::ChainInNode* chain) noexcept -> ZHLN::COM::Result<ZHLN::TextureID> override {
        const auto result = next.CreateTexture(chain);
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
        -> ZHLN::COM::Result<ZHLN::MaterialConfig> override {
        return next.GetMaterial(id);
    }
    auto AcquireMaterialView(ZHLN::MaterialID id) const noexcept
        -> ZHLN::COM::Result<ZHLN::IMaterialView*> override {
        return next.AcquireMaterialView(id);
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
    auto RetainJoints(uint32_t offset) noexcept -> ZHLN::COM::Result<void> override {
        return next.RetainJoints(offset);
    }
    void FreeJoints(uint32_t offset, uint32_t count) noexcept override {
        next.FreeJoints(offset, count);
    }
    auto UpdateJointMatrices(uint32_t offset, ZHLN::COM::Span<const ZHLN::Mat4x4> matrices) noexcept
        -> ZHLN::COM::Result<void> override {
        return next.UpdateJointMatrices(offset, matrices);
    }
    auto AllocateMorphDeltas(ZHLN::COM::Span<const float> deltas) noexcept
        -> ZHLN::COM::Result<uint32_t> override {
        return next.AllocateMorphDeltas(deltas);
    }
    void FreeMorphDeltas(uint32_t offset, uint32_t count) noexcept override {
        next.FreeMorphDeltas(offset, count);
    }

    auto CreateTextureCube(const ZHLN::COM::ChainInNode* chain) noexcept
        -> ZHLN::COM::Result<ZHLN::TextureID> override {
        return next.CreateTextureCube(chain);
    }
    auto CreateRenderTexture(ZHLN::Extent2D extent, ZHLN::TextureFormat format) noexcept
        -> ZHLN::COM::Result<ZHLN::TextureID> override {
        return next.CreateRenderTexture(extent, format);
    }
    void DestroyRenderTexture(ZHLN::TextureID texture) noexcept override {
        next.DestroyRenderTexture(texture);
    }
    auto SetEnvironmentRadiance(const ZHLN::COM::ChainInNode* chain) noexcept
        -> ZHLN::COM::Result<void> override {
        return next.SetEnvironmentRadiance(chain);
    }
    auto ClearEnvironmentRadiance() noexcept -> ZHLN::COM::Result<void> override {
        return next.ClearEnvironmentRadiance();
    }
    auto AcquireCapturedFrame() noexcept -> ZHLN::COM::Result<ZHLN::ICapturedFrame*> override {
        return next.AcquireCapturedFrame();
    }
    auto PacedDeltaTime() const noexcept -> ZHLN::COM::Option<float> override {
        return next.PacedDeltaTime();
    }
};

class NullEngine final: public ZHLN::COM::Implements<NullEngine, ZHLN::IEngine, ZHLN::IWindowHost> {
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
    auto Borrow(ZHLN::COM::InterfaceID, uint64_t) noexcept -> void* override {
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
    auto PrimaryWindow() const noexcept -> ZHLN::WindowID override {
        return {};
    }
    auto ListWindows() const noexcept -> ZHLN::COM::IArrayView<ZHLN::WindowID>* override {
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
    auto ReadClipboardText() const noexcept -> ZHLN::COM::Result<ZHLN::COM::IArrayView<char>*> override {
        return ZHLN::COM::MakeEmptyArrayView<char>();
    }
    void SetFileDropCallback(ZHLN::WindowID, ZHLN::FileDropCallback, void*) noexcept override {
    }
    auto ReadHostInput(ZHLN::WindowID, bool) noexcept -> ZHLN::HostInputInfo override {
        return ZHLN::HostInputInfo {};
    }
    void SubmitUI(ZHLN::WindowID, const ZHLN::COM::ChainInNode*) noexcept override {
    }

  private:
};

// ---------------------------------------------------------------------------
// Engine log capture. This is the engine-tier half of the framework's
// DiagnosticCaptureHook: a COM sink on a logger hub, installed as the ambient
// sink, counting validation/device-lost telemetry into the framework's
// counters and buffering per-case logs. It lives here, not in
// TestsFramework.hpp, so pure-CPU test binaries never name ILogger or Log.
// ---------------------------------------------------------------------------

[[nodiscard]] auto NativeLogSource(const ZHLN::WireLogSource source) noexcept -> ZHLN::LogSource {
    return ZHLN::LogSource {
        .file     = source.file.size != 0 ? std::string_view(source.file.data, source.file.size) : std::string_view {},
        .function = source.function.size != 0 ? std::string_view(source.function.data, source.function.size) : std::string_view {},
        .channel  = source.channel.size != 0 ? std::string_view(source.channel.data, source.channel.size) : std::string_view {},
        .line     = source.line,
    };
}

class CaptureLogger final: public ZHLN::COM::Implements<CaptureLogger, ZHLN::ILogger> {
  public:
    [[nodiscard]] auto IsEnabled(ZHLN::LogSeverity) const noexcept -> bool override {
        return true;
    }

    void Write(ZHLN::LogSeverity severity, ZHLN::WireLogSource source, ZHLN::COM::StringView message) const noexcept override {
        if (source.channel == std::string_view {"DeviceLost"}) {
            ZHLN::Test::g_deviceLost.fetch_add(1, std::memory_order::relaxed);
        } else if (source.channel == std::string_view {"Vulkan"} && severity == ZHLN::LogSeverity::Error) {
            ZHLN::Test::g_validationErrors.fetch_add(1, std::memory_order::relaxed);
        }
        const std::string line = ZHLN::FormatLogLine(
            severity, NativeLogSource(source),
            message.size != 0 ? std::string_view(message.data, message.size) : std::string_view {}, false
        );
        if (ZHLN::Test::g_captureEchoToStderr.load(std::memory_order::relaxed)) {
            std::fprintf(stderr, "%s\n", line.c_str());
        }
        std::scoped_lock lock(_mutex);
        if (_capturing) {
            if (_captured.size() >= kMaxCapturedLines) {
                _captured.erase(_captured.begin(), _captured.begin() + static_cast<std::ptrdiff_t>(kMaxCapturedLines / 4));
            }
            _captured.push_back(line);
        }
    }

    void Flush() const noexcept override {}

    void BeginCapture() noexcept {
        std::scoped_lock lock(_mutex);
        _captured.clear();
        _capturing = true;
    }

    auto EndCapture() noexcept -> std::vector<std::string> {
        std::scoped_lock lock(_mutex);
        _capturing = false;
        return std::move(_captured);
    }

  private:
    static constexpr size_t  kMaxCapturedLines = 512;
    mutable std::mutex       _mutex;
    mutable bool             _capturing = false;
    mutable std::vector<std::string> _captured;
};

inline auto CaptureSink() noexcept -> CaptureLogger* {
    static const ZHLN::COM::Ref<CaptureLogger> sink = [] {
        auto* created = new (std::nothrow) CaptureLogger();
        return ZHLN::COM::Ref<CaptureLogger>::Adopt(created);
    }();
    return sink.Get();
}

inline auto MakeCaptureSink(ZHLN::ILogger* logger) noexcept -> ZHLN::LogSink {
    if (logger == nullptr) {
        return {};
    }
    return ZHLN::LogSink {
        .filter = [](const ZHLN::LogSeverity severity, void* const userData) noexcept -> bool {
            const auto* target = static_cast<const ZHLN::ILogger*>(userData);
            return target != nullptr && target->IsEnabled(severity);
        },
        .write = [](const ZHLN::LogSeverity severity, const ZHLN::LogSource source, const std::string_view message, void* const userData) noexcept -> void {
            if (const auto* target = static_cast<const ZHLN::ILogger*>(userData); target != nullptr) {
                const ZHLN::WireLogSource wire {
                    .file     = ZHLN::COM::StringView(source.file),
                    .function = ZHLN::COM::StringView(source.function),
                    .channel  = ZHLN::COM::StringView(source.channel),
                    .line     = source.line,
                };
                target->Write(severity, wire, ZHLN::COM::StringView(message.data(), message.size()));
            }
        },
        .flush    = nullptr,
        .userData = logger,
    };
}

inline auto CaptureHub() noexcept -> ZHLN::ILoggerHub* {
    static const ZHLN::COM::Ref<ZHLN::ILoggerHub> hub = []() noexcept {
        auto made = ZHLN::CreateLogger(ZHLN::LogLevel::Verbose, ZHLN::ConsoleSinkConfig {.enabled = false});
        if (!made) return ZHLN::COM::Ref<ZHLN::ILoggerHub> {};
        (void) (*made)->AddSink(CaptureSink());
        return std::move(*made);
    }();
    static const bool installed = []() noexcept {
        if (hub.Get() != nullptr) {
            ZHLN::SetLogSink(MakeCaptureSink(hub.Get()));
        }
        return true;
    }();
    (void) installed;
    return hub.Get();
}

// Install the framework's diagnostic capture hook for every engine-tier
// binary that links this translation unit.
const bool kDiagnosticCaptureInstalled = [] {
    (void) CaptureHub();
    ZHLN::Test::SetDiagnosticCaptureHook({
        .beginCase = []() noexcept { CaptureSink()->BeginCapture(); },
        .endCase = [](std::vector<std::string>& outLines) noexcept { outLines = CaptureSink()->EndCapture(); },
        .onQuietMode = []() noexcept {
            ZHLN::SetLogLevel(ZHLN::LogSeverity::Off);
            if (auto* hub = CaptureHub()) hub->SetMinSeverity(ZHLN::LogSeverity::Off);
        },
    });
    return true;
}();

} // namespace

namespace ZHLN::Test {

struct GraphicsRollbackProbe::Impl {
    ForwardingGraphicsProbe probe;
    explicit Impl(IGraphicsDevice& next) noexcept: probe(next) {
    }
};

GraphicsRollbackProbe::GraphicsRollbackProbe(IGraphicsDevice& next):
    _impl(std::make_unique<Impl>(next)) {
}

GraphicsRollbackProbe::~GraphicsRollbackProbe() = default;

auto GraphicsRollbackProbe::Device() noexcept -> IGraphicsDevice& {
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
namespace {

// Test engines are created without App, so the harness installs the asset
// services itself: create, register, and let the registry own them (the
// local Ref drops; ClearServices at engine teardown releases them).
void InstallAssetServices(IEngine& engine) {
    auto* services = engine.Services();
    if (services == nullptr) {
        return;
    }
    if (!services->Query<IAssetLibrary>()) {
        if (auto library = Assets::CreateAssetLibrary(engine)) {
            (void)services->Register<IAssetLibrary>(library.Get());
        }
    }
    if (!services->Query<ISceneResourceCache>()) {
        if (auto cache = Assets::CreateSceneResourceCache(engine)) {
            (void)services->Register<ISceneResourceCache>(cache.Get());
        }
    }
    if (!services->Query<ITextureCache>()) {
        if (auto textures = Assets::CreateTextureCache(engine)) {
            (void)services->Register<ITextureCache>(textures.Get());
        }
    }
}

} // namespace


auto CreateHostEngine(const EngineConfig& cfg) -> std::expected<HostEngine, ZHLN::Test::TestFailure> {
    auto assets = Host::HostAssets::Create();
    if (!assets) {
        return std::unexpected(COM::Error::AllocationFailed);
    }
    auto engine = CreateEngine(cfg);
    if (!engine) {
        return std::unexpected(engine.error());
    }
    if (*engine) {
        InstallAssetServices(**engine);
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
    auto engine = CreateEngine(
        COM::InChain(
            AppConfig {.appName = String64(appName), .logLevel = logLevel},
            WindowConfig {.width = width, .height = height, .vsync = false, .headless = true},
            RenderConfig {.validationMode = validationMode}
        )
    );
    if (!engine) {
        return std::unexpected(engine.error());
    }
    if (*engine) {
        InstallAssetServices(**engine);
    }
    return HostEngine {.assets = std::move(assets), .engine = std::move(*engine)};
}

auto CreateHeadlessEngine(const EngineConfig& cfg) -> std::expected<COM::Ref<IEngine>, ZHLN::Test::TestFailure> {
    auto created = CreateEngine(cfg);
    if (created && *created) {
        InstallAssetServices(**created);
    }
    return created;
}

auto CreateHeadlessEngine(
    std::string_view appName,
    uint32_t         width,
    uint32_t         height,
    ValidationMode   validationMode,
    LogLevel         logLevel
) -> std::expected<COM::Ref<IEngine>, ZHLN::Test::TestFailure> {
    auto created = CreateEngine(
        COM::InChain(
            AppConfig {.appName = String64(appName), .logLevel = logLevel},
            WindowConfig {.width = width, .height = height, .vsync = false, .headless = true},
            RenderConfig {.validationMode = validationMode}
        )
    );
    if (created && *created) {
        InstallAssetServices(**created);
    }
    return created;
}

auto CreateLogicWorld() -> std::expected<COM::Ref<ILogicWorld>, ZHLN::Test::TestFailure> {
    return ZHLN::CreateLogicWorld();
}

auto MakeNullEngine() -> COM::Ref<IEngine> {
    return COM::Ref<IEngine>::Adopt(new NullEngine());
}

void ResetScene(IEngine& engine) {
    engine.ClearScene();
    engine.Graphics()->ApplySettings(GraphicsSettings {});
    auto&      camReg    = *engine.Entities();
    const Entity camEntity = camReg.UniqueEntity<Components::MainCameraTagComponent>();
    if (camEntity) {
        camReg.Patch<Components::CameraComponent>(camEntity, [](Components::CameraComponent& c) {
            c.camera = Camera {};
        });
    }
    const auto primary = engine.WindowHost()->PrimaryWindow();
    engine.WindowHost()->SubmitUI(primary, UISubmitInfo {});
    engine.WindowHost()->SetCursorMode(primary, CursorMode::System);
    engine.WindowHost()->CaptureMouse(primary, false);
}

void SetAntialiasing(IEngine& engine, AAMode mode) {
    IGraphicsDevice* graphics = engine.Graphics();
    if (graphics == nullptr) {
        return;
    }
    GraphicsSettings gfx  = graphics->Settings();
    gfx.antiAliasing.mode = mode;
    graphics->ApplySettings(gfx);
}

void DisableAA(IEngine& engine) {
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

auto CaptureSettingsOf(IEngine& engine) -> CaptureSettings {
    IGraphicsDevice* graphics = engine.Graphics();
    return graphics == nullptr ? DefaultCaptureSettings() : CaptureOf(graphics->Settings());
}

auto CameraSetupOf(IEntities& entities) -> CameraSetup {
    const Entity mainEntity = entities.UniqueEntity<Components::MainCameraTagComponent>();
    const auto*  camera     = mainEntity ? entities.Get<Components::CameraComponent>(mainEntity)
                                         : entities.Unique<Components::CameraComponent>();
    // A world without a unique camera still answers with the camera the engine
    // would have built, so a patch never carries zeroes a suite did not ask for.
    return camera == nullptr ? CameraOf(Components::CameraComponent {}) : CameraOf(*camera);
}

auto CameraSetupOf(IEngine& engine) -> CameraSetup {
    IEntities* entities = engine.Entities();
    return entities == nullptr ? CameraOf(Components::CameraComponent {}) : CameraSetupOf(*entities);
}

auto ApplyCaptureSettings(IEngine& engine, const CaptureSettings& settings) -> bool {
    IGraphicsDevice* graphics = engine.Graphics();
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

auto PlaceCamera(IEngine& engine, const CameraSetup& camera) -> bool {
    IEntities* entities = engine.Entities();
    if (entities == nullptr) {
        return false;
    }
    return PlaceCamera(*entities, camera);
}

auto PlaceCamera(IEntities& entities, const CameraSetup& camera) -> bool {
    auto apply = [&camera](auto& cameraComponent) {
        cameraComponent.camera.position = camera.position;
        cameraComponent.camera.yaw      = DegF {camera.yawDegrees};
        cameraComponent.camera.pitch    = DegF {camera.pitchDegrees};
        cameraComponent.camera.fov      = DegF {camera.fovDegrees};
    };
    if (const Entity mainEntity = entities.UniqueEntity<Components::MainCameraTagComponent>()) {
        return entities.Patch<Components::CameraComponent>(mainEntity, apply);
    }
    return entities.PatchUnique<Components::CameraComponent>(apply);
}

auto AddLight(IEntities& entities, const LightSetup& light) -> Entity {
    return entities.Spawn(
        Components::TransformComponent {.position = light.position, .rotation = light.rotation},
        LightComponentOf(light)
    );
}

auto AddLight(IEngine& engine, const LightSetup& light) -> Entity {
    IEntities* entities = engine.Entities();
    if (entities == nullptr) {
        return {};
    }
    return AddLight(*entities, light);
}

auto LightOf(IEntities& entities, Entity entity) -> std::optional<LightSetup> {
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

auto PlaceLight(IEntities& entities, Entity entity, const LightSetup& light) -> bool {
    const bool placed = entities.Patch<Components::TransformComponent>(entity, [&light](auto& transform) {
        transform.position = light.position;
        transform.rotation = light.rotation;
    });
    const bool lit = entities.Patch<Components::LightComponent>(entity, [&light](auto& component) {
        WriteInto(component, light);
    });
    return placed && lit;
}

auto LightEntities(IEntities& entities) -> std::vector<Entity> {
    return entities.EntitiesWith<Components::LightComponent>();
}

auto AddSun(IEngine& engine, const SunSetup& sun) -> Entity {
    LightSetup light {};
    light.kind      = LightKind::Sun;
    light.position  = sun.position;
    light.rotation  = Quat::FromEulerDegrees({{sun.rotationDegrees.x, sun.rotationDegrees.y, sun.rotationDegrees.z}});
    light.direction = sun.direction;
    light.color     = sun.color;
    light.intensity = sun.intensity;
    return AddLight(engine, light);
}

auto AddPointLight(IEngine& engine, const PointLightSetup& light) -> Entity {
    LightSetup setup {};
    setup.kind        = LightKind::Point;
    setup.position    = light.position;
    setup.color       = light.color;
    setup.intensity   = light.intensity;
    setup.range       = light.range;
    setup.castsShadow = light.castsShadow;
    return AddLight(engine, setup);
}

// --- Explicit cache-backed primitive composition ---------------------------
namespace {

struct PrimitiveOptions {
    Physics::Pose pose {};
    DrawFlags flags = DrawFlags::None;
    float cullRadius = -1.0f;
};

auto SpawnOptions(Physics::Pose pose, DrawFlags flags, float cullRadius = -1.0f) -> PrimitiveOptions {
    return PrimitiveOptions {.pose = pose, .flags = flags, .cullRadius = cullRadius};
}

auto SpawnCachedPrimitive(
    IEngine& engine, const PrimitiveRecipe& recipe, const PrimitiveOptions& options,
    const MaterialConfig* config = nullptr, MaterialID explicitMaterial = {}
) -> Entity {
    auto cache = engine.Services()->Query<ISceneResourceCache>();
    if (!cache) return {};
    const auto mesh = cache->AcquirePrimitive(recipe);
    if (!mesh.HasValue()) return {};

    MaterialID material = explicitMaterial;
    MaterialConfig materialConfig = config != nullptr ? *config : MaterialConfig::Basic();
    if (material.IsValid()) {
        if (!cache->RetainMaterial(material)) {
            cache->ReleaseMesh(mesh.Value().key);
            return {};
        }
        if (const auto current = engine.Graphics()->GetMaterial(material); current.HasValue()) materialConfig = current.Value();
    } else {
        const auto acquired = cache->AcquireMaterial(materialConfig);
        if (!acquired.HasValue()) {
            cache->ReleaseMesh(mesh.Value().key);
            return {};
        }
        material = acquired.Value();
    }

    const Components::TransformComponent transform {
        .position = options.pose.position.Cast<float>(),
        .rotation = options.pose.rotation,
        .scale = options.pose.scale,
    };
    const auto matrix = transform.GetLocalMatrix();
    const float radius = options.cullRadius >= 0.0f ? options.cullRadius : mesh.Value().boundsRadius;
    const Entity entity = engine.Entities()->Spawn(
        transform,
        Components::WorldTransformComponent {.world = matrix, .previous = matrix},
        Components::MeshComponent {
            .buffers = mesh.Value().buffers,
            .materialAsset = material,
            .cullRadius = radius,
            .flags = options.flags,
        },
        Components::PBRComponent {.roughness = materialConfig.roughness, .metallic = materialConfig.metallic}
    );
    if (!entity.IsValid() || engine.Entities()->Attach(entity, AssetResourceBindingComponent {
            .meshKey = mesh.Value().key, .materialKey = material
        }) == nullptr) {
        if (entity.IsValid()) engine.Entities()->Despawn(entity);
        cache->ReleaseMesh(mesh.Value().key);
        cache->ReleaseMaterial(material);
        return {};
    }
    return entity;
}

template <typename Shape>
auto SpawnCachedBody(
    IEngine& engine, const PrimitiveRecipe& recipe, const PrimitiveOptions& options,
    const MaterialConfig* config, Shape shape, bool dynamic
) -> Entity {
    const Entity entity = SpawnCachedPrimitive(engine, recipe, options, config);
    if (!entity.IsValid()) return {};
    if (dynamic) {
        if constexpr (Physics::DynamicShape<Shape>) {
            const auto result = engine.Simulation()->CreateDynamicBody(shape, options.pose, Physics::DynamicMotion {});
            if (!result.HasValue()) {
                engine.Entities()->Despawn(entity);
                return {};
            }
            if (engine.Entities()->Attach(entity, Components::DynamicBodyComponent {.bodyID = result.Value()}) == nullptr) {
                engine.Simulation()->DestroyBody(result.Value());
                engine.Entities()->Despawn(entity);
                return {};
            }
        } else {
            engine.Entities()->Despawn(entity);
            return {};
        }
    } else {
        const auto result = engine.Simulation()->CreateStaticBody(shape, options.pose);
        if (!result.HasValue()) {
            engine.Entities()->Despawn(entity);
            return {};
        }
        if (engine.Entities()->Attach(entity, Components::StaticBodyComponent {.bodyID = result.Value()}) == nullptr) {
            engine.Simulation()->DestroyBody(result.Value());
            engine.Entities()->Despawn(entity);
            return {};
        }
    }
    return entity;
}

} // namespace

auto AddFloor(IEngine& engine, float extent, FVec4 color) -> Entity {
    const auto config = MaterialConfig::Basic(color);
    return SpawnCachedPrimitive(engine, PrimitiveRecipe::Plane(extent), SpawnOptions({}, DrawFlags::None), &config);
}

auto AddFloor(
    IEngine& engine,
    float         extent,
    FVec4         color,
    MaterialID    material,
    DVec3         position,
    Quat          rotation
) -> Entity {
    // An explicit material ID wins over the colour: the caller named the
    // material, and a tint on top of it would be a second source of truth.
    (void)color;
    return SpawnCachedPrimitive(engine, PrimitiveRecipe::Plane(extent),
        SpawnOptions({.position = position, .rotation = rotation}, DrawFlags::None), nullptr, material);
}

auto AddFloor(
    IEngine& engine,
    float         extent,
    FVec4         color,
    float         roughness,
    float         metallic
) -> Entity {
    const auto config = MaterialConfig::Basic(color, roughness, metallic);
    return SpawnCachedPrimitive(engine, PrimitiveRecipe::Plane(extent), SpawnOptions({}, DrawFlags::None), &config);
}

auto AddPlane(
    IEngine& engine,
    float         extent,
    FVec4         color,
    DVec3         position,
    Quat          rotation,
    float         roughness,
    float         metallic,
    DrawFlags     flags,
    FVec3         scale
) -> Entity {
    const auto config = MaterialConfig::Basic(color, roughness, metallic);
    return SpawnCachedPrimitive(engine, PrimitiveRecipe::Plane(extent),
        SpawnOptions({.position = position, .rotation = rotation, .scale = scale}, flags), &config);
}

auto AddStaticFloor(IEngine& engine, float extent, FVec4 color) -> Entity {
    const auto config = MaterialConfig::Basic(color);
    return SpawnCachedBody(engine, PrimitiveRecipe::Plane(extent), SpawnOptions({}, DrawFlags::None), &config, Physics::Plane {}, false);
}

auto AddBox(
    IEngine& engine,
    FVec3         halfExtents,
    DVec3         position,
    Quat          rotation,
    DrawFlags     flags
) -> Entity {
    return SpawnCachedPrimitive(engine, PrimitiveRecipe::Box(halfExtents), SpawnOptions({.position = position, .rotation = rotation}, flags));
}

auto AddBox(
    IEngine& engine,
    FVec3         halfExtents,
    DVec3         position,
    MaterialID    material,
    Quat          rotation,
    DrawFlags     flags
) -> Entity {
    return SpawnCachedPrimitive(engine, PrimitiveRecipe::Box(halfExtents), SpawnOptions({.position = position, .rotation = rotation}, flags), nullptr, material);
}

auto AddBox(
    IEngine&              engine,
    FVec3                      halfExtents,
    DVec3                      position,
    const MaterialConfig& material,
    Quat                       rotation,
    DrawFlags                  flags
) -> Entity {
    return SpawnCachedPrimitive(engine, PrimitiveRecipe::Box(halfExtents), SpawnOptions({.position = position, .rotation = rotation}, flags), &material);
}

auto AddColoredBox(
    IEngine& engine,
    FVec3         halfExtents,
    DVec3         position,
    FVec4         color,
    float         roughness,
    float         metallic,
    Quat          rotation,
    DrawFlags     flags
) -> Entity {
    const auto config = MaterialConfig::Basic(color, roughness, metallic);
    return SpawnCachedPrimitive(engine, PrimitiveRecipe::Box(halfExtents), SpawnOptions({.position = position, .rotation = rotation}, flags), &config);
}

auto AddStaticBox(
    IEngine& engine,
    FVec3         halfExtents,
    DVec3         position,
    FVec4         color,
    Quat          rotation
) -> Entity {
    const auto config = MaterialConfig::Basic(color);
    return SpawnCachedBody(engine, PrimitiveRecipe::Box(halfExtents), SpawnOptions({.position = position, .rotation = rotation}, DrawFlags::None), &config, Physics::Box {halfExtents}, false);
}

auto AddDynamicBox(
    IEngine& engine,
    FVec3         halfExtents,
    DVec3         position,
    Quat          rotation
) -> Entity {
    return SpawnCachedBody(engine, PrimitiveRecipe::Box(halfExtents), SpawnOptions({.position = position, .rotation = rotation}, DrawFlags::None), nullptr, Physics::Box {halfExtents}, true);
}

auto AddSphere(
    IEngine& engine,
    float         radius,
    DVec3         position,
    DrawFlags     flags
) -> Entity {
    return SpawnCachedPrimitive(engine, PrimitiveRecipe::Sphere(radius), SpawnOptions({.position = position}, flags));
}

auto AddSphere(
    IEngine& engine,
    float         radius,
    DVec3         position,
    MaterialID    material,
    DrawFlags     flags
) -> Entity {
    return SpawnCachedPrimitive(engine, PrimitiveRecipe::Sphere(radius), SpawnOptions({.position = position}, flags), nullptr, material);
}

auto AddSphere(
    IEngine&              engine,
    float                      radius,
    DVec3                      position,
    const MaterialConfig& material,
    DrawFlags                  flags
) -> Entity {
    return SpawnCachedPrimitive(engine, PrimitiveRecipe::Sphere(radius), SpawnOptions({.position = position}, flags), &material);
}

auto SpawnPrefab(
    IAssetLibrary&   assets,
    uint64_t              hash,
    PrefabSpawnFlags flags
) -> std::vector<Entity> {
    return assets.Instantiate(hash, flags);
}

auto SpawnPrefab(
    IEngine&         engine,
    uint64_t              hash,
    PrefabSpawnFlags flags
) -> std::vector<Entity> {
    const auto assets = engine.Services()->Query<IAssetLibrary>();
    return assets ? SpawnPrefab(*assets, hash, flags) : std::vector<Entity> {};
}

auto SpawnPrefabAt(
    IEngine&         engine,
    uint64_t              hash,
    DVec3                 position,
    MaterialID            material,
    PrefabSpawnFlags flags
) -> std::vector<Entity> {
    const auto assets = engine.Services()->Query<IAssetLibrary>();
    if (!assets) return {};
    return material.IsValid()
               ? assets->Instantiate(hash, Physics::Pose {.position = position}, flags, material)
               : assets->Instantiate(hash, Physics::Pose {.position = position}, flags);
}

auto SpawnStaticPrefab(
    IAssetLibrary&   assets,
    uint64_t              hash,
    DVec3                 position,
    PrefabSpawnFlags flags
) -> std::vector<Entity> {
    return assets.InstantiateStatic(hash, Physics::Pose {.position = position}, flags);
}

auto MakeMat(IGraphicsDevice& gfx, const MaterialConfig& config) -> MaterialID {
    return gfx.CreateMaterial(config).ValueOr(MaterialID {});
}

auto MakeMat(IEngine& engine, const MaterialConfig& config) -> MaterialID {
    return MakeMat(*engine.Graphics(), config);
}

auto MakeMat(
    IGraphicsDevice& gfx,
    FVec4                 baseColor,
    float                 roughness,
    float                 metallic,
    FVec3                 emissive
) -> MaterialID {
    return gfx.CreateMaterial(MaterialConfig {
                                  .baseColor = baseColor,
                                  .emissive  = emissive,
                                  .metallic  = metallic,
                                  .roughness = roughness,
                              })
        .ValueOr(MaterialID {});
}

auto MakeMat(
    IEngine& engine,
    FVec4         baseColor,
    float         roughness,
    float         metallic,
    FVec3         emissive
) -> MaterialID {
    return MakeMat(*engine.Graphics(), baseColor, roughness, metallic, emissive);
}

auto MakeMat(
    IGraphicsDevice&                gfx,
    const MaterialConfig&           config,
    const Material::Transmission& transmission
) -> MaterialID {
    return gfx.CreateMaterial(config, transmission).ValueOr(MaterialID {});
}

auto MakeMat(
    IGraphicsDevice&              gfx,
    const MaterialConfig&         config,
    const Material::Anisotropy& anisotropy
) -> MaterialID {
    return gfx.CreateMaterial(config, anisotropy).ValueOr(MaterialID {});
}

auto RegisterMat(
    IGraphicsDevice&                       gfx,
    MaterialID                                  id,
    const MaterialConfig&                  config,
    std::span<const MaterialSlotTransform> transforms
) -> bool {
    if (!transforms.empty()) {
        return gfx.RegisterMaterial(
                      id,
                      config,
                      MaterialTransformOverrides {
                          .transforms = COM::Span<const MaterialSlotTransform>(transforms.data(), transforms.size()),
                      }
                  )
            .HasValue();
    }
    return gfx.RegisterMaterial(id, config).HasValue();
}

auto MakeTex(
    IGraphicsDevice&      gfx,
    Extent2D                   extent,
    std::span<const std::byte> rgba8,
    bool                       isSRGB,
    bool                       generateMips
) -> TextureID {
    const auto format = isSRGB ? TextureFormat::RGBA8_SRGB : TextureFormat::RGBA8_UNorm;
    const auto mips   = generateMips ? MipMode::Generate : MipMode::Single;
    return gfx.CreateTexture(extent, rgba8, format, mips).ValueOr(TextureID {});
}

auto MakeTex(
    IGraphicsDevice&    gfx,
    Extent2D                 extent,
    std::span<const uint8_t> rgba8,
    bool                     isSRGB,
    bool                     generateMips
) -> TextureID {
    const auto format = isSRGB ? TextureFormat::RGBA8_SRGB : TextureFormat::RGBA8_UNorm;
    const auto mips   = generateMips ? MipMode::Generate : MipMode::Single;
    return gfx.CreateTexture(extent, rgba8, format, mips).ValueOr(TextureID {});
}

auto MakeTex(
    IGraphicsDevice&     gfx,
    Extent2D                  extent,
    std::span<const uint32_t> rgba8,
    bool                      isSRGB,
    bool                      generateMips
) -> TextureID {
    const auto format = isSRGB ? TextureFormat::RGBA8_SRGB : TextureFormat::RGBA8_UNorm;
    const auto mips   = generateMips ? MipMode::Generate : MipMode::Single;
    return gfx.CreateTexture(extent, rgba8, format, mips).ValueOr(TextureID {});
}

auto MakeCubeTex(
    IGraphicsDevice&                          gfx,
    std::span<const std::span<const std::byte>, 6> faces,
    uint32_t                                       side
) -> TextureID {
    TextureCubeCreateInfo info {.faceSize = side};
    for (size_t i = 0; i < 6; ++i) {
        info.faces[i] = COM::Span<const std::byte>(faces[i].data(), faces[i].size());
    }
    return gfx.CreateTextureCube(info).ValueOr(TextureID {});
}

auto MakeRenderTex(IGraphicsDevice& gfx, Extent2D extent, bool hdr) -> TextureID {
    const auto format = hdr ? TextureFormat::RGBA16F : TextureFormat::RGBA8_UNorm;
    return gfx.CreateRenderTexture(extent, format).ValueOr(TextureID {});
}

auto UploadIndexedMesh(
    IGraphicsDevice&               gfx,
    std::span<const VertexPosition>     positions,
    std::span<const uint32_t>           indices,
    std::span<const VertexTangentFrame> tangentFrames,
    std::span<const VertexSurface>      surfaces,
    bool                                buildBLAS
) -> MeshBuffers {
    return MeshUpload::Upload(
               gfx, MeshUpload::Streams::From(positions, indices, tangentFrames, surfaces), MeshUpload::Options {.buildBLAS = buildBLAS}
    )
        .ValueOr(MeshBuffers {});
}

// The three shape uploads a suite borrows: the geometry comes from the CPU
// generator, the device only sees streams, and the caller owns MeshUpload::Destroy.
auto MakeBoxMesh(IGraphicsDevice& gfx, FVec3 halfExtents, bool buildBLAS) -> MeshBuffers {
    const auto mesh = GeometryPrimitives::MakeBox(halfExtents);
    return MeshUpload::Upload(
               gfx, MeshUpload::Streams::From(mesh.positions, mesh.indices, mesh.tangentFrames, mesh.surfaces),
               MeshUpload::Options {.buildBLAS = buildBLAS}
    )
        .ValueOr(MeshBuffers {});
}

auto MakePlaneMesh(IGraphicsDevice& gfx, float extent, bool buildBLAS) -> MeshBuffers {
    const auto mesh = GeometryPrimitives::MakePlane(extent);
    return MeshUpload::Upload(
               gfx, MeshUpload::Streams::From(mesh.positions, mesh.indices, mesh.tangentFrames, mesh.surfaces),
               MeshUpload::Options {.buildBLAS = buildBLAS}
    )
        .ValueOr(MeshBuffers {});
}

auto MakeConeMesh(IGraphicsDevice& gfx, float radius, float height, bool buildBLAS) -> MeshBuffers {
    const auto mesh = GeometryPrimitives::MakeCone(radius, height);
    return MeshUpload::Upload(
               gfx, MeshUpload::Streams::From(mesh.positions, mesh.indices, mesh.tangentFrames, mesh.surfaces),
               MeshUpload::Options {.buildBLAS = buildBLAS}
    )
        .ValueOr(MeshBuffers {});
}

auto AllocBuffer(
    IGraphicsDevice& gfx,
    BufferUsage           usage,
    size_t                byteSize,
    uint32_t              elementStride
) -> BufferID {
    return gfx.AllocateBuffer(usage, byteSize, elementStride).ValueOr(BufferID {});
}

auto MakeBuffer(
    IGraphicsDevice&      gfx,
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
    IGraphicsDevice&           gfx,
    const MeshUpload::Streams& streams,
    bool                       buildBLAS
) -> MeshBuffers {
    return MeshUpload::Upload(gfx, streams, MeshUpload::Options {.buildBLAS = buildBLAS}).ValueOr(MeshBuffers {});
}

auto AddStaticBoxBody(
    ISimulation& sim,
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
    ISimulation&         sim,
    Physics::CollisionShapeID shapeId,
    DVec3                     position,
    Quat                      rotation
) -> Physics::StaticBodyID {
    return sim.CreateStaticBody(
                  shapeId,
                  Physics::Pose {.position = position, .rotation = rotation}
              )
        .ValueOr(Physics::StaticBodyID {});
}

auto AddKinematicBoxBody(
    ISimulation& sim,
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
    ISimulation& sim,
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
    ISimulation& sim,
    DVec3             position
) -> Physics::CharacterID {
    return sim.CreateCharacter(
        Physics::Capsule {.halfHeight = 0.5f, .radius = 0.3f},
        Physics::CharacterBody {.position = position}
    ).ValueOr(Physics::CharacterID {});
}

} // namespace ZHLN::Test::Scene
