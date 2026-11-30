#include <UI/HostUI.hpp>
// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include <Zahlen/Math/Angles.hpp>
#include <Zahlen/Math/Transform.hpp>
#include <Zahlen/Math/Quat.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/COM/IState.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include "TestsFramework.hpp"
#include "extras/profile/PerfBaseline.hpp"
#include "helpers/HeadlessEngineFixture.hpp"

// clang-format off
// clang-format on
#include <Zahlen/Math/Camera.hpp>
#include <Zahlen/ECS/Components.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/Math/Math3D.hpp>
#include <Zahlen/Core/Profiler.hpp>
#include <Zahlen/Render/CapturedFrame.hpp>
#include <Zahlen/Threading/TaskSystem.hpp>
#include <Zahlen/Threading/Thread.hpp>
#include <UI/GUI.hpp>
#include <Zahlen/Render/GraphicsSettings.hpp>
#include <Zahlen/Render/GpuEnums.hpp>
#include <Zahlen/Render/RenderIDs.hpp>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <expected>
#include <functional>
#include <format>
#include <memory>
#include <numbers>
#include <numeric>
#include <random>
#include <string>
#include <string_view>
#include <vector>

// ============================================================================
// Error Codes
// ============================================================================

enum class RenderPerfTestError : uint8_t {
    EngineInitFailed               ZHLN_ANNOTATION(ZHLN::Description<"Failed to initialize headless Engine context for render performance test."> {}) = 1,
    GeometryThroughputFailed       ZHLN_ANNOTATION(ZHLN::Description<"Mass geometry and instance submission failed throughput gate."> {}),
    LightingThroughputFailed       ZHLN_ANNOTATION(ZHLN::Description<"Clustered lighting with multi-light stress failed throughput gate."> {}),
    ParticleThroughputFailed       ZHLN_ANNOTATION(ZHLN::Description<"GPU particle simulation & rendering failed throughput gate."> {}),
    VolumetricsThroughputFailed    ZHLN_ANNOTATION(ZHLN::Description<"Volumetric fog and lighting injection failed throughput gate."> {}),
    DecalsThroughputFailed         ZHLN_ANNOTATION(ZHLN::Description<"Mass screen-space decal projection failed throughput gate."> {}),
    UICompositeThroughputFailed    ZHLN_ANNOTATION(ZHLN::Description<"Immediate-mode UI rendering and batch composition failed throughput gate."> {}),
    PostProcessingThroughputFailed ZHLN_ANNOTATION(ZHLN::Description<"Post-processing, spatial AA, and tonemapping failed throughput gate."> {}),
    RayTracingThroughputFailed     ZHLN_ANNOTATION(ZHLN::Description<"Hardware Ray Tracing (RTR / RT Shadows) failed throughput gate."> {}),
    UnifiedMasterBenchmarkFailed ZHLN_ANNOTATION(ZHLN::Description<"Unified master graphics benchmark failed performance or image verification criteria."> {}),
    ValidationErrorsRaised       ZHLN_ANNOTATION(ZHLN::Description<"Vulkan validation layer reported errors during benchmark execution."> {}),
};

// ============================================================================
// Image Verification & Environment Helpers
// ============================================================================

namespace {

using RgbImage = ZHLN::Test::Image::RgbImage;

[[nodiscard]] uint32_t CountLitPixels(const RgbImage& img, uint8_t threshold = 15) {
    if (!img.Valid()) {
        return 0;
    }
    uint32_t lit = 0;
    for (size_t i = 0; i < img.rgb.size(); i += 3) {
        if (img.rgb[i + 0] > threshold || img.rgb[i + 1] > threshold || img.rgb[i + 2] > threshold) {
            lit++;
        }
    }
    return lit;
}

auto GenerateProceduralDecalTexture(uint32_t size, uint8_t r, uint8_t g, uint8_t b) -> std::vector<uint32_t> {
    std::vector<uint32_t> pixels(static_cast<size_t>(size * size));
    const float           center = static_cast<float>(size) * 0.5f;

    for (uint32_t y = 0; y < size; ++y) {
        for (uint32_t x = 0; x < size; ++x) {
            float dx   = (static_cast<float>(x) - center) / center;
            float dy   = (static_cast<float>(y) - center) / center;
            float dist = std::sqrt(dx * dx + dy * dy);

            uint8_t alpha        = (dist <= 0.85f) ? static_cast<uint8_t>((1.0f - dist) * 255.0f) : 0;
            pixels[y * size + x] = (static_cast<uint32_t>(alpha) << 24) | (static_cast<uint32_t>(b) << 16) | (static_cast<uint32_t>(g) << 8) |
                                   static_cast<uint32_t>(r);
        }
    }
    return pixels;
}

struct RenderPerfEnvironment {
    static void Init() {
        ZHLN::Fiber::InitMainThread();
        ZHLN::TaskSystem::Init(4, 64, ZHLN::kMinimumFiberStackSize);
        
    }

    static void Shutdown() {
        ZHLN::TaskSystem::Shutdown();
    }
};

auto CreateTestEngine(uint32_t width, uint32_t height, ZHLN::ValidationMode mode) -> ZHLN::COM::Ref<ZHLN::COM::IEngine> {

    const ZHLN::EngineConfig cfg {
        .physics = {.maxBodies = 2048, .maxBodyPairs = 4096, .maxContactConstraints = 4096, .tempAllocatorSize = 16 * 1024 * 1024},
        .appName        = (mode == ZHLN::ValidationMode::On) ? "Render Performance [Validation ON]" : "Render Performance [Raw Throughput]",
        .width          = width,
        .height         = height,
        .vsync          = false,
        .fullscreen     = false,
        .validationMode = mode,
        .headless       = true,
    };

    auto engineRes = ZHLN::COM::CreateEngine(cfg);
    if (!engineRes) {
        return {};
    }

    auto engine = std::move(engineRes.value());
    return engine;
}

void PrepareEngineForTest(ZHLN::COM::IEngine& engine) {
    auto& rc = *engine.Graphics();

    // 1. Reset UI callbacks
    (void)engine.SubmitUI(engine.PrimaryWindow(), ZHLN::COM::UISubmitInfo {});

    // 2. Clear ECS entities, reset graph locals, reset World culling counters,
    //    and re-seed the baseline camera/input/debug entities.
    engine.ClearScene();

    (void) rc;

    // 4. Reset the main camera framing to defaults.
    auto& camReg = *engine.Entities();
    const auto camEntity = camReg.SingletonEntity<ZHLN::Components::MainCameraTagComponent>().ValueOr(ZHLN::Entity {});
    camReg.Patch<ZHLN::Components::CameraComponent>(camEntity, [](ZHLN::Components::CameraComponent& c) { c.camera = ZHLN::Camera {}; });
    engine.State()->ResetCullingStats();
}

void TickEngine(ZHLN::COM::IEngine& engine, uint32_t frameCount, float dt = 1.0f / 60.0f, const std::function<void(float)>& drawUI = {}) {
    for (uint32_t i = 0; i < frameCount; ++i) {
        engine.ProcessEvents();
        if (drawUI) drawUI(dt);
        (void) engine.Tick(dt);
    }
}

const char* GetModeLabel(ZHLN::ValidationMode mode) {
    return (mode == ZHLN::ValidationMode::On) ? "Validation: ON" : "Validation: OFF (Raw Throughput)";
}

// ============================================================================
// Benchmark Execution Functions (Reusing Engine)
// ============================================================================

auto RunGeometryTest(ZHLN::COM::IEngine& engine, ZHLN::ValidationMode mode) -> std::expected<void, ZHLN::ErrorCode> {
    ZHLN::Test::SetTimeout(30);
    ZHLN::Println("\n  {}--- GPU Subsystem 1: Mass Geometry & Culling [{}] ---{}", ZHLN::Color::Cyan, GetModeLabel(mode), ZHLN::Color::Reset);

    PrepareEngineForTest(engine);

    auto& reg = *engine.Entities();
    auto& rc = *engine.Graphics();

    (void)engine.Graphics()->PatchSettings([](auto& gfx) { gfx.environment.fullBright = 1; });

    constexpr size_t kGridCols = 40;
    constexpr size_t kGridRows = 40;

    auto goldMat = rc.CreateMaterial(ZHLN::COM::MaterialConfig {.baseColor = {1.0f, 0.84f, 0.0f, 1.0f}, .metallic = 1.0f, .roughness = 0.2f});
    auto blueMat = rc.CreateMaterial(ZHLN::COM::MaterialConfig {.baseColor = {0.1f, 0.4f, 0.9f, 1.0f}, .metallic = 0.0f, .roughness = 0.5f});

    for (size_t r = 0; r < kGridRows; ++r) {
        for (size_t c = 0; c < kGridCols; ++c) {
            float posX = (static_cast<float>(c) - kGridCols * 0.5f) * 2.0f;
            float posZ = (static_cast<float>(r) - kGridRows * 0.5f) * 2.0f;
            const ZHLN::Entity box = engine.Assets()->SpawnBox(
                {0.5f, 0.5f, 0.5f},
                ZHLN::COM::SpawnPose {.position = {posX, 0.5, posZ}},
                (r % 2 == 0) ? *goldMat : *blueMat
            ).ValueOr(ZHLN::Entity {});
            // A box has three vertex streams and three meshlet buffers. Fail
            // immediately rather than timing a scene with invalid geometry.
            const auto meshComp = reg.Get<ZHLN::Components::MeshComponent>(box);
            if (!ZHLN::Test::ExpectTrue((meshComp != nullptr))) {
                return std::unexpected(RenderPerfTestError::GeometryThroughputFailed);
            }
            const auto meshOpt = rc.FindMesh(meshComp->meshAsset);
            if (!ZHLN::Test::ExpectTrue(meshOpt.HasValue())) {
                return std::unexpected(RenderPerfTestError::GeometryThroughputFailed);
            }
            const auto& mesh = meshOpt.value;
            if (!ZHLN::Test::ExpectNe(mesh.posBuffer, ZHLN::BufferID {}) ||
                !ZHLN::Test::ExpectNe(mesh.tangentFrameBuffer, ZHLN::BufferID {}) ||
                !ZHLN::Test::ExpectNe(mesh.surfaceBuffer, ZHLN::BufferID {}) ||
                !ZHLN::Test::ExpectNe(mesh.meshletBuffer, ZHLN::BufferID {}) ||
                !ZHLN::Test::ExpectNe(mesh.meshletVertexBuffer, ZHLN::BufferID {}) ||
                !ZHLN::Test::ExpectNe(mesh.meshletTriBuffer, ZHLN::BufferID {})) {
                return std::unexpected(RenderPerfTestError::GeometryThroughputFailed);
            }
        }
    }

    const bool camOk = engine.Entities()->PatchSingleton<ZHLN::Components::CameraComponent>([](auto& c) {
        auto& cam    = c.camera;
        cam.position = {0.0f, 25.0f, -50.0f};
        cam.yaw      = ZHLN::DegF{90.0f};
        cam.pitch    = ZHLN::DegF{-30.0f};
        cam.fov      = ZHLN::DegF{60.0f};
    });
    if (!ZHLN::Test::ExpectTrue(camOk)) {
        return std::unexpected(ZHLN::ErrorCode(ZHLN::Test::TestFrameworkError::AssertionFailed));
    }

    uint32_t valBefore = ZHLN::Test::ValidationErrorCount();

    constexpr uint32_t         kFrames = 60;
    ZHLN::Test::BenchmarkTimer timer;
    for (uint32_t f = 0; f < kFrames; ++f) {
        float angle = static_cast<float>(f) * 0.05f;
        reg.PatchSingleton<ZHLN::Components::CameraComponent>([angle](auto& c) {
            c.camera.position = {std::sin(angle) * 50.0f, 25.0f, std::cos(angle) * 50.0f};
            c.camera.yaw      = ZHLN::RadF{std::atan2(-c.camera.position.z, -c.camera.position.x)}.ToDegrees();
        });

        // The orbit moves the camera every frame, and the engine renders from the
        // registry's copy: the pose is written back before the tick.

        engine.ProcessEvents();
        (void) engine.Tick(1.0f / 60.0f);
    }
    double durationMs = timer.ElapsedMilliseconds();

    uint32_t valRaised = ZHLN::Test::ValidationErrorCount() - valBefore;
    if (mode == ZHLN::ValidationMode::On) {
        ZHLN::Test::ExpectEq(valRaised, 0u);
    }

    ZHLN::Test::ExpectGt(engine.State()->CullingStats().TotalObjects, engine.State()->CullingStats().CulledObjects);
    ZHLN::Test::ExpectGt(engine.State()->CullingStats().TotalTriangles, 0);

    ZHLN::Println(
        "    [Geometry & Culling] 60 frames x 1,600 Meshes in {:.2f} ms ({:.2f} FPS, {:.2f} kTris/frame)", durationMs, (kFrames * 1000.0) / durationMs,
        engine.State()->CullingStats().TotalTriangles / 1000.0
    );
    ZHLN::Test::VerifyBaseline(
        mode == ZHLN::ValidationMode::On ? "render.geometry_culling_60f.val_on" : "render.geometry_culling_60f.val_off", durationMs, 25.0
    );

    return {};
}

auto RunLightingTest(ZHLN::COM::IEngine& engine, ZHLN::ValidationMode mode) -> std::expected<void, ZHLN::ErrorCode> {
    ZHLN::Test::SetTimeout(30);
    ZHLN::Println("\n  {}--- GPU Subsystem 2: Clustered Forward+ Lighting [{}] ---{}", ZHLN::Color::Cyan, GetModeLabel(mode), ZHLN::Color::Reset);

    PrepareEngineForTest(engine);

    auto& reg = *engine.Entities();

    (void)engine.Graphics()->PatchSettings([](auto& gfx) {
        gfx.environment.fullBright      = 0;
        gfx.environment.ambientExposure = 8.0f;
    });

    (void)engine.Assets()->SpawnPlane(
        100.0f, {0.6f, 0.6f, 0.65f, 1.0f},
        ZHLN::COM::SpawnVisualOverride {.roughness = 0.5f, .metallic = 0.0f}
    );

    constexpr size_t          kLightCount = 64;
    std::vector<ZHLN::Entity> lightEntities;
    lightEntities.reserve(kLightCount);

    for (size_t i = 0; i < kLightCount; ++i) {
        float     hue = static_cast<float>(i) / static_cast<float>(kLightCount);
        ZHLN::FVec3 color{std::sin(hue * 6.28f) * 0.5f + 0.5f, std::sin((hue + 0.33f) * 6.28f) * 0.5f + 0.5f, std::sin((hue + 0.66f) * 6.28f) * 0.5f + 0.5f};

        auto l = reg.Spawn(
            ZHLN::Components::TransformComponent {.position = ZHLN::FVec3{0.0f, 2.0f, 0.0f}}, ZHLN::Components::LightComponent {
                                                                                                .type      = ZHLN::LightType::Point,
                                                                                                .color     = color,
                                                                                                .intensity = 150.0f,
                                                                                                .range     = 18.0f,
                                                                                            }
        );
        lightEntities.push_back(l);
    }

    const bool camOk = engine.Entities()->PatchSingleton<ZHLN::Components::CameraComponent>([](auto& c) {
        auto& cam = c.camera;
        cam.position = {0.0f, 12.0f, -30.0f};
        cam.yaw      = ZHLN::DegF{90.0f};
        cam.pitch    = ZHLN::DegF{-20.0f};
    });
    if (!ZHLN::Test::ExpectTrue(camOk)) {
        return std::unexpected(ZHLN::ErrorCode(ZHLN::Test::TestFrameworkError::AssertionFailed));
    }

    constexpr uint32_t         kFrames = 60;
    ZHLN::Test::BenchmarkTimer timer;
    for (uint32_t f = 0; f < kFrames; ++f) {
        float time = static_cast<float>(f) * 0.05f;

        for (size_t i = 0; i < kLightCount; ++i) {
            float phase = time + static_cast<float>(i) * 0.2f;
            float lx    = std::sin(phase * 1.2f) * (15.0f + static_cast<float>(i % 5) * 3.0f);
            float lz    = std::cos(phase * 0.9f) * (15.0f + static_cast<float>(i % 4) * 3.0f);
            float ly    = 1.5f + std::sin(phase * 2.0f) * 0.8f;

            reg.Patch<ZHLN::Components::TransformComponent>(lightEntities[i], [&](auto& t) { t.position = {lx, ly, lz}; });
        }

        engine.ProcessEvents();
        (void) engine.Tick(1.0f / 60.0f);
    }
    double durationMs = timer.ElapsedMilliseconds();

    ZHLN::Println("    [Clustered Lighting] 60 frames x 64 Moving Point Lights in {:.2f} ms ({:.2f} FPS)", durationMs, (kFrames * 1000.0) / durationMs);
    ZHLN::Test::VerifyBaseline(
        mode == ZHLN::ValidationMode::On ? "render.clustered_lighting_60f.val_on" : "render.clustered_lighting_60f.val_off", durationMs, 25.0
    );

    return {};
}

auto RunParticlesTest(ZHLN::COM::IEngine& engine, ZHLN::ValidationMode mode) -> std::expected<void, ZHLN::ErrorCode> {
    ZHLN::Test::SetTimeout(30);
    ZHLN::Println("\n  {}--- GPU Subsystem 3: GPU Particle System [{}] ---{}", ZHLN::Color::Cyan, GetModeLabel(mode), ZHLN::Color::Reset);

    PrepareEngineForTest(engine);

    auto& reg = *engine.Entities();
    auto& rc = *engine.Graphics();

    constexpr uint32_t  kMaxParticles = 20000;
    ZHLN::TextureID fireTex       = rc.CreateProceduralTexture("vfx_perf_spark", ZHLN::Extent2D{64, 64}, GenerateProceduralDecalTexture(64, 255, 200, 50), true).ValueOr(ZHLN::TextureID {});

    reg.Spawn(
        ZHLN::Components::TransformComponent {.position = ZHLN::FVec3{0.0f, 0.0f, 0.0f}}, ZHLN::Components::ParticleEmitterComponent {
                                                                                            .params =
                                                                                                {.gravity     = {0.0f, -4.0f, 0.0f},
                                                                                                 .drag        = 0.1f,
                                                                                                 .turbulence  = {1.5f, 1.5f, 1.5f},
                                                                                                 .spawnOrigin = {0.0f, 0.5f, 0.0f},
                                                                                                 .spawnRadius = 5.0f,
                                                                                                 .initVelMin  = {-4.0f, 4.0f, -4.0f},
                                                                                                 .lifetimeMin = 1.5f,
                                                                                                 .initVelMax  = {4.0f, 12.0f, 4.0f},
                                                                                                 .lifetimeMax = 3.0f,
                                                                                                 .startColor  = {1.0f, 0.6f, 0.1f, 1.0f},
                                                                                                 .endColor    = {1.0f, 0.1f, 0.0f, 0.0f},
                                                                                                 .startSize   = {0.2f, 0.2f},
                                                                                                 .endSize     = {0.0f, 0.0f},
                                                                                                 .alignment   = ZHLN::ParticleAlignment::CameraBillboard,
                                                                                                 },
                                                                                            .textureAsset = fireTex,
                                                                                            .maxParticles = kMaxParticles,
                                                                                            .active       = true,
                                                                                            .additive     = true
                                                                                        }
    );

    const bool camOk = engine.Entities()->PatchSingleton<ZHLN::Components::CameraComponent>([](auto& c) {
        auto& cam = c.camera;
        cam.position = {0.0f, 8.0f, -20.0f};
        cam.yaw      = ZHLN::DegF{90.0f};
        cam.pitch    = ZHLN::DegF{-15.0f};
    });
    if (!ZHLN::Test::ExpectTrue(camOk)) {
        return std::unexpected(ZHLN::ErrorCode(ZHLN::Test::TestFrameworkError::AssertionFailed));
    }

    constexpr uint32_t         kFrames = 60;
    ZHLN::Test::BenchmarkTimer timer;
    TickEngine(engine, kFrames);
    double durationMs = timer.ElapsedMilliseconds();

    ZHLN::Println("    [GPU Particles] 60 frames x 20,000 Active Particles in {:.2f} ms ({:.2f} FPS)", durationMs, (kFrames * 1000.0) / durationMs);
    ZHLN::Test::VerifyBaseline(mode == ZHLN::ValidationMode::On ? "render.gpu_particles_60f.val_on" : "render.gpu_particles_60f.val_off", durationMs, 25.0);

    return {};
}

auto RunVolumetricsTest(ZHLN::COM::IEngine& engine, ZHLN::ValidationMode mode) -> std::expected<void, ZHLN::ErrorCode> {
    ZHLN::Test::SetTimeout(30);
    ZHLN::Println("\n  {}--- GPU Subsystem 4: Volumetric Fog & Scattering [{}] ---{}", ZHLN::Color::Cyan, GetModeLabel(mode), ZHLN::Color::Reset);

    PrepareEngineForTest(engine);

    auto& reg = *engine.Entities();

    reg.Spawn(
        ZHLN::Components::TransformComponent {.position = ZHLN::FVec3{0.0f, 40.0f, 0.0f}},
        ZHLN::Components::LightComponent {
            .type = ZHLN::LightType::Sun, .color = ZHLN::FVec3{1.0f, 0.95f, 0.85f}, .intensity = 180.0f, .direction = ZHLN::FVec3{0.5f, 0.8f, 0.3f}.Normalized()
        }
    );

    reg.Spawn(
        ZHLN::Components::VolumetricFogComponent {
            .density         = 0.05f,
            .heightFalloff   = 0.02f,
            .heightOffset    = 0.0f,
            .anisotropy      = 0.65f,
            .scatteringColor = ZHLN::FVec3{0.85f, 0.90f, 1.0f},
            .noiseScale      = 0.05f,
            .noiseSpeed      = 1.2f,
            .noiseIntensity  = 0.6f,
            .enableNoise     = 1
        }
    );

    (void)engine.Assets()->SpawnPlane(80.0f, {0.3f, 0.3f, 0.35f, 1.0f});

    const bool camOk = engine.Entities()->PatchSingleton<ZHLN::Components::CameraComponent>([](auto& c) {
        auto& cam = c.camera;
        cam.position = {0.0f, 3.0f, -25.0f};
        cam.yaw      = ZHLN::DegF{90.0f};
        cam.pitch    = ZHLN::DegF{0.0f};
    });
    if (!ZHLN::Test::ExpectTrue(camOk)) {
        return std::unexpected(ZHLN::ErrorCode(ZHLN::Test::TestFrameworkError::AssertionFailed));
    }

    constexpr uint32_t         kFrames = 60;
    ZHLN::Test::BenchmarkTimer timer;
    TickEngine(engine, kFrames);
    double durationMs = timer.ElapsedMilliseconds();

    ZHLN::Println("    [Volumetric Fog] 60 frames x 3D Noise Froxel Ray-Marching in {:.2f} ms ({:.2f} FPS)", durationMs, (kFrames * 1000.0) / durationMs);
    ZHLN::Test::VerifyBaseline(mode == ZHLN::ValidationMode::On ? "render.volumetric_fog_60f.val_on" : "render.volumetric_fog_60f.val_off", durationMs, 25.0);

    return {};
}

auto RunDecalsTest(ZHLN::COM::IEngine& engine, ZHLN::ValidationMode mode) -> std::expected<void, ZHLN::ErrorCode> {
    ZHLN::Test::SetTimeout(30);
    ZHLN::Println("\n  {}--- GPU Subsystem 5: Screen-Space Decal Projections [{}] ---{}", ZHLN::Color::Cyan, GetModeLabel(mode), ZHLN::Color::Reset);

    PrepareEngineForTest(engine);

    auto& reg = *engine.Entities();
    auto& rc = *engine.Graphics();

    (void)engine.Assets()->SpawnBox(
        {25.0f, 15.0f, 0.5f},
        ZHLN::COM::SpawnPose {.position = {0, 7.5, 0}},
        ZHLN::COM::SpawnVisualOverride {.color = {0.2f, 0.2f, 0.2f, 1.0f}}
    );

    auto decalPixels = GenerateProceduralDecalTexture(64, 255, 40, 20);
    auto decalTex    = rc.CreateProceduralTexture("vfx_perf_decal", ZHLN::Extent2D{64, 64}, decalPixels, true).ValueOr(ZHLN::TextureID {});

    constexpr size_t kDecalCount = 100;
    for (size_t i = 0; i < kDecalCount; ++i) {
        float posX = -20.0f + static_cast<float>(i % 20) * 2.0f;
        float posY = 1.5f + static_cast<float>(i / 20) * 2.5f;

        const ZHLN::FVec3  pos{posX, posY, 0.0f};
        const auto world = ZHLN::ComposeTransform(pos, ZHLN::Quat::Identity(), {2.5f, 2.5f, 2.5f});

        reg.Spawn(
            ZHLN::Components::TransformComponent {.position = pos, .scale = ZHLN::FVec3{2.5f, 2.5f, 2.5f}},
            ZHLN::Components::WorldTransformComponent {.world = world, .previous = world},
            ZHLN::Components::DecalComponent {.albedoMap = decalTex, .roughness = 0.8f, .metallic = 0.1f}
        );
    }

    const bool camOk = engine.Entities()->PatchSingleton<ZHLN::Components::CameraComponent>([](auto& c) {
        auto& cam = c.camera;
        cam.position = {0.0f, 7.5f, -18.0f};
        cam.yaw      = ZHLN::DegF{90.0f};
        cam.pitch    = ZHLN::DegF{0.0f};
    });
    if (!ZHLN::Test::ExpectTrue(camOk)) {
        return std::unexpected(ZHLN::ErrorCode(ZHLN::Test::TestFrameworkError::AssertionFailed));
    }

    constexpr uint32_t         kFrames = 60;
    ZHLN::Test::BenchmarkTimer timer;
    TickEngine(engine, kFrames);
    double durationMs = timer.ElapsedMilliseconds();

    ZHLN::Println("    [Screen-Space Decals] 60 frames x 100 Projected Decals in {:.2f} ms ({:.2f} FPS)", durationMs, (kFrames * 1000.0) / durationMs);
    ZHLN::Test::VerifyBaseline(mode == ZHLN::ValidationMode::On ? "render.screen_decals_60f.val_on" : "render.screen_decals_60f.val_off", durationMs, 25.0);

    return {};
}

auto RunUITest(ZHLN::COM::IEngine& engine, ZHLN::ValidationMode mode) -> std::expected<void, ZHLN::ErrorCode> {
    ZHLN::Test::SetTimeout(30);
    ZHLN::Println("\n  {}--- GPU Subsystem 6: Immediate-Mode UI Compositing [{}] ---{}", ZHLN::Color::Cyan, GetModeLabel(mode), ZHLN::Color::Reset);

    PrepareEngineForTest(engine);

    ZHLN::HostUI hostUI(engine);
    ZHLN::GUI::Context perfGui(hostUI.GetFontAtlas());
    auto composeUI = [&](float frameDt) {
        hostUI.BeginFrame();
        perfGui.SetFontAtlas(hostUI.GetFontAtlas());
        ZHLN::GUI::Frame ui = perfGui.BeginFrame(hostUI.ConsumeInput(frameDt));

        ui.Box(
            "PerfDashboard",
            ZHLN::GUI::BoxConfig {
                .width     = {.fixed = 1200.0f, .fit = false},
                .height    = {.fixed = 680.0f, .fit = false},
                .padding   = 10.0f,
                .gap       = 6.0f,
                .direction = ZHLN::GUI::Direction::Column
            },
            [&]() {
                for (int row = 0; row < 100; ++row) {
                    std::string rowId = std::format("row_{}", row);
                    ui.Box(
                        rowId,
                        ZHLN::GUI::BoxConfig {
                            .height     = {.fixed = 40.0f, .fit = false},
                            .color      = {0.08f, 0.12f, 0.18f, 0.9f},
                            .gap        = 10.0f,
                            .direction  = ZHLN::GUI::Direction::Row,
                            .alignCross = ZHLN::GUI::Alignment::Center
                        },
                        [&]() {
                            ui.Text(std::format("Telemetry Stream #{} [Bandwidth: 14.8 MB/s | Status: OK]", row));
                            ui.Button("Execute Command");
                        }
                    );
                }
            }
        );

        (void) hostUI.Submit(std::move(ui).End());
    };

    constexpr uint32_t         kFrames = 60;
    ZHLN::Test::BenchmarkTimer timer;
    TickEngine(engine, kFrames, 1.0f / 60.0f, composeUI);
    double durationMs = timer.ElapsedMilliseconds();

    ZHLN::Println("    [UI Compositor] 60 frames x 10 Complex Panels + SDF Text in {:.2f} ms ({:.2f} FPS)", durationMs, (kFrames * 1000.0) / durationMs);
    ZHLN::Test::VerifyBaseline(mode == ZHLN::ValidationMode::On ? "render.ui_compositor_60f.val_on" : "render.ui_compositor_60f.val_off", durationMs, 25.0);

    return {};
}

auto RunPostProcessingTest(ZHLN::COM::IEngine& engine, ZHLN::ValidationMode mode) -> std::expected<void, ZHLN::ErrorCode> {
    ZHLN::Test::SetTimeout(30);
    ZHLN::Println("\n  {}--- GPU Subsystem 7: Post-Processing & AA Stack [{}] ---{}", ZHLN::Color::Cyan, GetModeLabel(mode), ZHLN::Color::Reset);

    PrepareEngineForTest(engine);

    auto& reg = *engine.Entities();

    if (const auto cams = reg.EntitiesWith<ZHLN::Components::MainCameraTagComponent>()) {
        for (ZHLN::Entity camEnt: *cams) {
            (void)camEnt;
            (void)engine.Graphics()->PatchSettings([](auto& gfx) { gfx.antiAliasing.mode        = ZHLN::AAMode::SMAA; });
        }
    }

    (void)engine.Graphics()->PatchSettings([](auto& gfx) {
        gfx.environment.fullBright      = 0;
        gfx.environment.ambientExposure = 10.0f;
        gfx.post.vignetteIntensity      = 1.2f;
        gfx.post.vignettePower          = 1.6f;
        gfx.post.enableSSR              = 1;
    });

    (void)engine.Assets()->SpawnBox(
        {2.0f, 2.0f, 2.0f},
        ZHLN::COM::SpawnPose {.position = {0, 2, 0}},
        ZHLN::COM::SpawnVisualOverride {.roughness = 0.3f, .metallic = 0.8f}
    );

    constexpr uint32_t         kFrames = 60;
    ZHLN::Test::BenchmarkTimer timer;
    TickEngine(engine, kFrames);
    double durationMs = timer.ElapsedMilliseconds();

    ZHLN::Println(
        "    [Post-Processing & AA] 60 frames x (SMAA + Tonemap + SSR + Vignette) in {:.2f} ms ({:.2f} FPS)", durationMs, (kFrames * 1000.0) / durationMs
    );
    ZHLN::Test::VerifyBaseline(mode == ZHLN::ValidationMode::On ? "render.postprocess_smaa_60f.val_on" : "render.postprocess_smaa_60f.val_off", durationMs, 25.0);

    return {};
}

auto RunRayTracingTest(ZHLN::COM::IEngine& engine, ZHLN::ValidationMode mode) -> std::expected<void, ZHLN::ErrorCode> {
    ZHLN::Test::SetTimeout(30);
    ZHLN::Println("\n  {}--- GPU Subsystem 8: Hardware Ray Tracing (RTR / RT Shadows) [{}] ---{}", ZHLN::Color::Cyan, GetModeLabel(mode), ZHLN::Color::Reset);

    auto& rc = *engine.Graphics();
    if (!rc.Info().ValueOr(ZHLN::COM::GraphicsDeviceInfo {}).rayTracingSupported) {
        ZHLN::Println("    [SKIP] Device does not support Hardware Ray Tracing (VK_KHR_ray_tracing / VK_KHR_ray_query).");
        return {};
    }

    PrepareEngineForTest(engine);

    auto& reg = *engine.Entities();

    (void)engine.Graphics()->PatchSettings([](auto& gfx) {
        gfx.environment.fullBright       = 0;
        gfx.environment.ambientExposure  = 6.0f;
        gfx.post.enableSSR               = 0;
        gfx.rayTracing.enableReflections = true;
        gfx.post.mode                    = 0;
    });

    reg.Spawn(
        ZHLN::Components::TransformComponent {.position = ZHLN::FVec3{40.0f, 50.0f, 30.0f}},
        ZHLN::Components::LightComponent {
            .type = ZHLN::LightType::Sun, .color = ZHLN::FVec3{1.0f, 0.98f, 0.94f}, .intensity = 180.0f, .direction = ZHLN::FVec3{0.5f, 0.7f, 0.35f}.Normalized()
        }
    );

    auto mirrorMat = rc.CreateMaterial(ZHLN::COM::MaterialConfig {.baseColor = {0.92f, 0.92f, 0.95f, 1.0f}, .metallic = 1.0f, .roughness = 0.02f});
    (void)engine.Assets()->SpawnPlane(
        100.0f, {0.92f, 0.92f, 0.95f, 1.0f},
        *mirrorMat
    );

    constexpr size_t kGridDim  = 20;
    auto             chromeMat = rc.CreateMaterial(ZHLN::COM::MaterialConfig {.baseColor = {0.95f, 0.95f, 0.95f, 1.0f}, .metallic = 1.0f, .roughness = 0.05f});
    auto             goldMat   = rc.CreateMaterial(ZHLN::COM::MaterialConfig {.baseColor = {1.0f, 0.76f, 0.14f, 1.0f}, .metallic = 1.0f, .roughness = 0.15f});

    for (size_t r = 0; r < kGridDim; ++r) {
        for (size_t c = 0; c < kGridDim; ++c) {
            float posX = (static_cast<float>(c) - kGridDim * 0.5f) * 2.5f;
            float posZ = (static_cast<float>(r) - kGridDim * 0.5f) * 2.5f;

            (void)engine.Assets()->SpawnBox(
                {0.5f, 0.5f, 0.5f},
                ZHLN::COM::SpawnPose {.position = {posX, 0.5, posZ}},
                (r % 2 == 0) ? *chromeMat : *goldMat
            );
        }
    }

    auto emissiveMat = rc.CreateMaterial(
        ZHLN::COM::MaterialConfig {.baseColor = {1.0f, 0.1f, 0.1f, 1.0f}, .emissive = {24.0f, 2.0f, 2.0f}, .metallic = 0.0f, .roughness = 0.5f}
    );
    const ZHLN::Entity emissiveCube = engine.Assets()->SpawnBox(
        {2.0f, 2.0f, 2.0f},
        ZHLN::COM::SpawnPose {.position = {0.0, 5.0, 0.0}},
        *emissiveMat
    ).ValueOr(ZHLN::Entity {});

    const bool camOk = engine.Entities()->PatchSingleton<ZHLN::Components::CameraComponent>([](auto& c) {
        auto& cam = c.camera;
        cam.position = {0.0f, 14.0f, -32.0f};
        cam.yaw      = ZHLN::DegF{90.0f};
        cam.pitch    = ZHLN::DegF{-22.0f};
        cam.fov      = ZHLN::DegF{60.0f};
    });
    if (!ZHLN::Test::ExpectTrue(camOk)) {
        return std::unexpected(ZHLN::ErrorCode(ZHLN::Test::TestFrameworkError::AssertionFailed));
    }

    constexpr uint32_t         kFrames = 60;
    ZHLN::Test::BenchmarkTimer timer;
    for (uint32_t f = 0; f < kFrames; ++f) {
        float t = static_cast<float>(f) * 0.05f;
        reg.Patch<ZHLN::Components::TransformComponent>(emissiveCube, [&](auto& trans) {
            trans.position = {std::sin(t) * 15.0f, 4.0f + std::sin(t * 2.0f) * 2.0f, std::cos(t) * 15.0f};
        });

        engine.ProcessEvents();
        (void) engine.Tick(1.0f / 60.0f);
    }
    double durationMs = timer.ElapsedMilliseconds();

    const std::string ppmPath  = "headless_rt_isolated_output.ppm";
    const RgbImage outputImg = ZHLN::Test::Headless::Capture(engine, ppmPath);
    if (!outputImg.Valid()) {
        return std::unexpected(RenderPerfTestError::RayTracingThroughputFailed);
    }
    ZHLN::Test::Image::WritePPM(ppmPath, outputImg); // diagnostic mirror
    uint32_t litPixels = CountLitPixels(outputImg, 15);

    ZHLN::Test::ExpectGt(litPixels, 30000u);
    ZHLN::Println(
        "    [Hardware Ray Tracing] 60 frames x 400 TLAS Instances (RTR + RT Shadows) in {:.2f} ms ({:.2f} FPS, Shaded Px: {})", durationMs,
        (kFrames * 1000.0) / durationMs, litPixels
    );
    ZHLN::Test::VerifyBaseline(mode == ZHLN::ValidationMode::On ? "render.hw_ray_tracing_60f.val_on" : "render.hw_ray_tracing_60f.val_off", durationMs, 30.0);

    return {};
}

auto RunGrandMasterTest(ZHLN::COM::IEngine& engine, ZHLN::ValidationMode mode) -> std::expected<void, ZHLN::ErrorCode> {
    ZHLN::Test::SetTimeout(60);

    ZHLN::Println("\n  {}================================================================{}", ZHLN::Color::Yellow, ZHLN::Color::Reset);
    ZHLN::Println("  {}--- UNIFIED GRAND MASTER GPU BENCHMARK [{}] ---{}", ZHLN::Color::Yellow, GetModeLabel(mode), ZHLN::Color::Reset);
    ZHLN::Println("  {}================================================================{}", ZHLN::Color::Yellow, ZHLN::Color::Reset);

    PrepareEngineForTest(engine);

    auto& reg = *engine.Entities();
    auto& rc = *engine.Graphics();

    const bool useHardwareRT = rc.Info().ValueOr(ZHLN::COM::GraphicsDeviceInfo {}).rayTracingSupported;
    ZHLN::Println("    [Pipeline Configuration] Hardware Ray Tracing Available: {}", useHardwareRT ? "YES (RTR Active)" : "NO (SSR Fallback)");

    // 1. Scene Backdrop & Floor
    auto floorMat = rc.CreateMaterial(ZHLN::COM::MaterialConfig {.baseColor = {0.85f, 0.85f, 0.90f, 1.0f}, .metallic = 0.8f, .roughness = 0.08f});
    (void)engine.Assets()->SpawnPlane(
        120.0f, {0.85f, 0.85f, 0.90f, 1.0f},
        *floorMat
    );

    // 2. Geometry Population (600 Distinct PBR Meshes with RT Reflection Targets)
    constexpr size_t kCols = 25;
    constexpr size_t kRows = 24;

    auto goldMat   = rc.CreateMaterial(ZHLN::COM::MaterialConfig {.baseColor = {1.0f, 0.76f, 0.14f, 1.0f}, .metallic = 1.0f, .roughness = 0.12f});
    auto redMat    = rc.CreateMaterial(ZHLN::COM::MaterialConfig {.baseColor = {0.9f, 0.1f, 0.1f, 1.0f}, .metallic = 0.0f, .roughness = 0.4f});
    auto chromeMat = rc.CreateMaterial(ZHLN::COM::MaterialConfig {.baseColor = {0.98f, 0.98f, 0.98f, 1.0f}, .metallic = 1.0f, .roughness = 0.02f});

    for (size_t r = 0; r < kRows; ++r) {
        for (size_t c = 0; c < kCols; ++c) {
            float posX = (static_cast<float>(c) - kCols * 0.5f) * 3.0f;
            float posZ = (static_cast<float>(r) - kRows * 0.5f) * 3.0f;
            auto  mat  = (c % 3 == 0) ? *goldMat : ((c % 3 == 1) ? *redMat : *chromeMat);

            (void)engine.Assets()->SpawnBox(
                {0.6f, 0.6f, 0.6f},
                ZHLN::COM::SpawnPose {.position = {posX, 0.6, posZ}},
                mat
            );
        }
    }

    // 3. Clustered Forward+ Multi-Light Grid (48 Dynamic Point Lights + Sun)
    reg.Spawn(
        ZHLN::Components::TransformComponent {.position = ZHLN::FVec3{0.0f, 50.0f, 0.0f}},
        ZHLN::Components::LightComponent {
            .type = ZHLN::LightType::Sun, .color = ZHLN::FVec3{1.0f, 0.98f, 0.92f}, .intensity = 160.0f, .direction = ZHLN::FVec3{0.6f, 0.75f, 0.4f}.Normalized()
        }
    );

    constexpr size_t          kLightCount = 48;
    std::vector<ZHLN::Entity> dynamicLights;
    dynamicLights.reserve(kLightCount);

    for (size_t i = 0; i < kLightCount; ++i) {
        float hue = static_cast<float>(i) / static_cast<float>(kLightCount);
        auto  l   = reg.Spawn(
            ZHLN::Components::TransformComponent {.position = ZHLN::FVec3{0.0f, 2.0f, 0.0f}},
            ZHLN::Components::LightComponent {
                .type      = ZHLN::LightType::Point,
                .color     = ZHLN::FVec3{std::sin(hue * 6.28f) * 0.5f + 0.5f, 0.8f, std::cos(hue * 6.28f) * 0.5f + 0.5f},
                .intensity = 220.0f,
                .range     = 20.0f,
            }
        );
        dynamicLights.push_back(l);
    }

    // 4. GPU Particle Emitter (10,000 Particles)
    auto sparkTex = rc.CreateProceduralTexture("vfx_perf_spark", ZHLN::Extent2D{64, 64}, GenerateProceduralDecalTexture(64, 255, 180, 40), true).ValueOr(ZHLN::TextureID {});
    reg.Spawn(
        ZHLN::Components::TransformComponent {.position = ZHLN::FVec3{0.0f, 1.0f, 0.0f}}, ZHLN::Components::ParticleEmitterComponent {
                                                                                            .params =
                                                                                                {.gravity     = {0.0f, -2.5f, 0.0f},
                                                                                                 .drag        = 0.15f,
                                                                                                 .turbulence  = {2.0f, 1.0f, 2.0f},
                                                                                                 .spawnOrigin = {0.0f, 1.0f, 0.0f},
                                                                                                 .spawnRadius = 15.0f,
                                                                                                 .initVelMin  = {-3.0f, 4.0f, -3.0f},
                                                                                                 .lifetimeMin = 2.0f,
                                                                                                 .initVelMax  = {3.0f, 10.0f, 3.0f},
                                                                                                 .lifetimeMax = 4.0f,
                                                                                                 .startColor  = {1.0f, 0.7f, 0.2f, 1.0f},
                                                                                                 .endColor    = {1.0f, 0.1f, 0.0f, 0.0f},
                                                                                                 .startSize   = {0.25f, 0.25f},
                                                                                                 .endSize     = {0.0f, 0.0f},
                                                                                                 .alignment   = ZHLN::ParticleAlignment::CameraBillboard,
                                                                                                 },
                                                                                            .textureAsset = sparkTex,
                                                                                            .maxParticles = 10000,
                                                                                            .active       = true,
                                                                                            .additive     = true
                                                                                        }
    );

    // 5. Volumetric Fog Environment
    reg.Spawn(
        ZHLN::Components::VolumetricFogComponent {
            .density         = 0.035f,
            .heightFalloff   = 0.025f,
            .heightOffset    = 0.0f,
            .anisotropy      = 0.55f,
            .scatteringColor = ZHLN::FVec3{0.8f, 0.88f, 1.0f},
            .noiseScale      = 0.04f,
            .noiseSpeed      = 1.0f,
            .noiseIntensity  = 0.5f,
            .enableNoise     = 1
        }
    );

    // 6. Screen-Space Projected Decals (50 Decals)
    for (size_t i = 0; i < 50; ++i) {
        float            posX  = -30.0f + static_cast<float>(i % 10) * 6.5f;
        float            posZ  = -30.0f + static_cast<float>(i / 10) * 12.0f;
        const ZHLN::FVec3  pos   = {posX, 0.01f, posZ};
        const auto world = ZHLN::ComposeTransform(pos, ZHLN::Quat::Identity(), {2.5f, 2.5f, 2.5f});

        reg.Spawn(
            ZHLN::Components::TransformComponent {.position = pos, .scale = ZHLN::FVec3{2.5f, 2.5f, 2.5f}},
            ZHLN::Components::WorldTransformComponent {.world = world, .previous = world},
            ZHLN::Components::DecalComponent {.albedoMap = sparkTex, .roughness = 0.9f, .metallic = 0.0f}
        );
    }

    // 7. Immediate-Mode UI HUD Callback
    ZHLN::HostUI hostUI(engine);
    ZHLN::GUI::Context hudGui(hostUI.GetFontAtlas());
    auto composeUI = [&](float frameDt) {
        hostUI.BeginFrame();
        hudGui.SetFontAtlas(hostUI.GetFontAtlas());
        ZHLN::GUI::Frame ui = hudGui.BeginFrame(hostUI.ConsumeInput(frameDt));

        ui.Box(
            "GrandBenchmarkHUD",
            ZHLN::GUI::BoxConfig {
                .width     = {.fixed = 380.0f, .fit = false},
                .height    = {.fixed = 240.0f, .fit = false},
                .padding   = 12.0f,
                .gap       = 4.0f,
                .direction = ZHLN::GUI::Direction::Column
            },
            [&]() {
                ui.Text("GRAND MASTER RENDER BENCHMARK", 12.0f, {0.3f, 0.85f, 1.0f, 1.0f});
                ui.Text(std::format("Frame: {} | Mode: {}", engine.CurrentFrame(), useHardwareRT ? "Hardware RTR + Shadows" : "Forward+ SSR"));
                ui.Text(std::format("Validation: {}", GetModeLabel(mode)));
                ui.Text("PBR Meshes: 600 | Clustered Lights: 49");
                ui.Text("GPU Particles: 10,000 | Volumetric Froxels: Active");

                ui.Row(8.0f, [&]() {
                    ui.Button("Capture Frame");
                    ui.Button("Toggle Stats");
                });
            }
        );

        (void) hostUI.Submit(std::move(ui).End());
    };

    // 8. Configure Post-Processing
    if (const auto cams = reg.EntitiesWith<ZHLN::Components::MainCameraTagComponent>()) {
        for (ZHLN::Entity camEnt: *cams) {
            (void)camEnt;
            (void)engine.Graphics()->PatchSettings([](auto& gfx) { gfx.antiAliasing.mode        = ZHLN::AAMode::SMAA; });
        }
    }

    (void)engine.Graphics()->PatchSettings([useHardwareRT](auto& gfx) {
        gfx.environment.fullBright       = 0;
        gfx.environment.ambientExposure  = 10.0f;
        gfx.post.vignetteIntensity       = 1.15f;
        gfx.post.enableSSR               = useHardwareRT ? 0 : 1;
        gfx.rayTracing.enableReflections = useHardwareRT;
    });

    const bool camOk = engine.Entities()->PatchSingleton<ZHLN::Components::CameraComponent>([](auto& c) {
        c.camera.fov = ZHLN::DegF{60.0f};
    });
    if (!ZHLN::Test::ExpectTrue(camOk)) {
        return std::unexpected(ZHLN::ErrorCode(ZHLN::Test::TestFrameworkError::AssertionFailed));
    }

    uint32_t valBefore = ZHLN::Test::ValidationErrorCount();

    // 9. Execute 120 Frame Heavy Benchmark Simulation (Framework Managed)
    constexpr uint32_t         kTotalFrames = 120;
    const double               avgLimitPct  = (mode == ZHLN::ValidationMode::On) ? 20.0 : 35.0;
    const std::string          testName     = (mode == ZHLN::ValidationMode::On) ? "render.master.val_on" : "render.master.val_off";
    // The per-machine frame baseline below is the throughput gate. An
    // absolute FPS minimum would grade the host GPU (including Lavapipe CI)
    // rather than detect a regression in this renderer.
    const auto stats = ZHLN::Test::BenchmarkFrames(testName)
                     .Warmup(0)
                     .Frames(kTotalFrames)
                     .AvgLimit(avgLimitPct)
                     .P99Limit(50.0)
                     .Run([&](uint32_t f) {
                         float t = static_cast<float>(f) * 0.035f;
                         reg.PatchSingleton<ZHLN::Components::CameraComponent>([t](auto& c) {
                             c.camera.position = {std::sin(t) * 45.0f, 18.0f + std::sin(t * 1.5f) * 6.0f, std::cos(t) * 45.0f};
                             c.camera.yaw      = ZHLN::RadF{std::atan2(-c.camera.position.z, -c.camera.position.x)}.ToDegrees();
                             c.camera.pitch    = ZHLN::DegF{-18.0f + std::sin(t * 2.0f) * 4.0f};
                         });

                         // The orbit moves the camera every frame, and the engine renders
                         // from the registry's copy: the pose is written back before the tick.

                         for (size_t i = 0; i < kLightCount; ++i) {
                             float phase = t * 1.5f + static_cast<float>(i) * 0.3f;
                             float lx    = std::sin(phase * 0.8f) * (20.0f + static_cast<float>(i % 4) * 4.0f);
                             float lz    = std::cos(phase * 1.1f) * (20.0f + static_cast<float>(i % 3) * 4.0f);
                             float ly    = 1.2f + std::sin(phase * 2.5f) * 0.8f;

                             reg.Patch<ZHLN::Components::TransformComponent>(dynamicLights[i], [&](auto& trans) { trans.position = {lx, ly, lz}; });
                         }

                         engine.ProcessEvents();
                         composeUI(1.0f / 60.0f);
                         (void) engine.Tick(1.0f / 60.0f);
                     });

    // 10. Frame Capture Verification
    const std::string ppmPath  = (mode == ZHLN::ValidationMode::On) ? "headless_master_rt_val_on.ppm" : "headless_master_rt_val_off.ppm";
    const RgbImage outputImg = ZHLN::Test::Headless::Capture(engine, ppmPath);
    if (!outputImg.Valid()) {
        return std::unexpected(RenderPerfTestError::UnifiedMasterBenchmarkFailed);
    }
    ZHLN::Test::Image::WritePPM(ppmPath, outputImg); // diagnostic mirror
    uint32_t litPixels = CountLitPixels(outputImg, 15);

    uint32_t valRaised = ZHLN::Test::ValidationErrorCount() - valBefore;
    if (mode == ZHLN::ValidationMode::On) {
        ZHLN::Test::ExpectEq(valRaised, 0u);
        if (valRaised > 0) {
            return std::unexpected(RenderPerfTestError::ValidationErrorsRaised);
        }
    }

    ZHLN::Println("    [Throughput] Render Rate: {:.2f} FPS (mean {:.2f} ms/frame)", stats.avgFps, stats.avgFrameMs);
    ZHLN::Println("    [Image Validation] Captured resolution: {}x{}, Shaded Pixels: {}", outputImg.width, outputImg.height, litPixels);

    // The benchmark already checked average and p99 frame times against the
    // last run on this machine. Keep absolute gates for rendering correctness,
    // not a hardware-dependent 25 FPS floor.
    ZHLN::Test::ExpectTrue(outputImg.Valid());
    ZHLN::Test::ExpectGt(litPixels, 50000u);

    if (litPixels <= 50000u || !outputImg.Valid()) {
        return std::unexpected(RenderPerfTestError::UnifiedMasterBenchmarkFailed);
    }

    return {};
}

} // namespace

// ============================================================================
// Concrete Suite Bindings
// ============================================================================

namespace {

// Same gate as the throughput suite below: these cases compare against a stored
// baseline, so a reading taken beside other workers is a report about the host
// rather than about the renderer.
struct ZHLN_ANNOTATION(ZHLN::Test::WaitIdle<"baseline comparison reads the GPU alone"> {}) RenderPerformanceValidationSuite {
    static inline ZHLN::COM::Ref<ZHLN::COM::IEngine> s_engine;

    RenderPerformanceValidationSuite() {
        RenderPerfEnvironment::Init();
        s_engine = CreateTestEngine(1280, 720, ZHLN::ValidationMode::On);
    }
    ~RenderPerformanceValidationSuite() {
        s_engine = {};
        RenderPerfEnvironment::Shutdown();
    }

    struct Tests {
        // s_engine is built in the suite constructor, which cannot propagate
        // failure; every test re-checks it so a failed Engine::Create reports
        // the error enum instead of binding a null Engine reference (UBSan).
        auto isolated_01_mass_geometry_and_culling() -> std::expected<void, ZHLN::ErrorCode> {
            if (!ZHLN::Test::ExpectTrue(static_cast<bool>(s_engine))) {
                return std::unexpected(RenderPerfTestError::EngineInitFailed);
            }
            return RunGeometryTest(*s_engine, ZHLN::ValidationMode::On);
        }
        auto isolated_02_clustered_lighting_stress() -> std::expected<void, ZHLN::ErrorCode> {
            if (!ZHLN::Test::ExpectTrue(static_cast<bool>(s_engine))) {
                return std::unexpected(RenderPerfTestError::EngineInitFailed);
            }
            return RunLightingTest(*s_engine, ZHLN::ValidationMode::On);
        }
        auto isolated_03_gpu_particle_simulation_throughput() -> std::expected<void, ZHLN::ErrorCode> {
            if (!ZHLN::Test::ExpectTrue(static_cast<bool>(s_engine))) {
                return std::unexpected(RenderPerfTestError::EngineInitFailed);
            }
            return RunParticlesTest(*s_engine, ZHLN::ValidationMode::On);
        }
        auto isolated_04_volumetric_fog_throughput() -> std::expected<void, ZHLN::ErrorCode> {
            if (!ZHLN::Test::ExpectTrue(static_cast<bool>(s_engine))) {
                return std::unexpected(RenderPerfTestError::EngineInitFailed);
            }
            return RunVolumetricsTest(*s_engine, ZHLN::ValidationMode::On);
        }
        auto isolated_05_screen_space_decals_throughput() -> std::expected<void, ZHLN::ErrorCode> {
            if (!ZHLN::Test::ExpectTrue(static_cast<bool>(s_engine))) {
                return std::unexpected(RenderPerfTestError::EngineInitFailed);
            }
            return RunDecalsTest(*s_engine, ZHLN::ValidationMode::On);
        }
        auto isolated_06_gui_rendering_composition_throughput() -> std::expected<void, ZHLN::ErrorCode> {
            if (!ZHLN::Test::ExpectTrue(static_cast<bool>(s_engine))) {
                return std::unexpected(RenderPerfTestError::EngineInitFailed);
            }
            return RunUITest(*s_engine, ZHLN::ValidationMode::On);
        }
        auto isolated_07_post_processing_stack_throughput() -> std::expected<void, ZHLN::ErrorCode> {
            if (!ZHLN::Test::ExpectTrue(static_cast<bool>(s_engine))) {
                return std::unexpected(RenderPerfTestError::EngineInitFailed);
            }
            return RunPostProcessingTest(*s_engine, ZHLN::ValidationMode::On);
        }
        auto isolated_08_hardware_ray_tracing_throughput() -> std::expected<void, ZHLN::ErrorCode> {
            if (!ZHLN::Test::ExpectTrue(static_cast<bool>(s_engine))) {
                return std::unexpected(RenderPerfTestError::EngineInitFailed);
            }
            return RunRayTracingTest(*s_engine, ZHLN::ValidationMode::On);
        }
        auto unified_09_grand_master_ray_traced_benchmark() -> std::expected<void, ZHLN::ErrorCode> {
            if (!ZHLN::Test::ExpectTrue(static_cast<bool>(s_engine))) {
                return std::unexpected(RenderPerfTestError::EngineInitFailed);
            }
            return RunGrandMasterTest(*s_engine, ZHLN::ValidationMode::On);
        }
    };
};

} // namespace

namespace {

// These cases are throughput gates: each one reports a baseline ratio, so a
// reading taken while another worker is still running is a regression report
// about the machine, not about the renderer. WaitIdle quiesces the other pools
// for the duration of the case.
struct ZHLN_ANNOTATION(ZHLN::Test::WaitIdle<"throughput gate reads the GPU alone"> {}) RenderPerformanceThroughputSuite {
    static inline ZHLN::COM::Ref<ZHLN::COM::IEngine> s_engine;

    RenderPerformanceThroughputSuite() {
        RenderPerfEnvironment::Init();
        s_engine = CreateTestEngine(1280, 720, ZHLN::ValidationMode::Off);
    }
    ~RenderPerformanceThroughputSuite() {
        s_engine = {};
        RenderPerfEnvironment::Shutdown();
    }

    struct Tests {
        // Same contract as the validation suite above: guard before dereference.
        auto isolated_01_mass_geometry_and_culling() -> std::expected<void, ZHLN::ErrorCode> {
            if (!ZHLN::Test::ExpectTrue(static_cast<bool>(s_engine))) {
                return std::unexpected(RenderPerfTestError::EngineInitFailed);
            }
            return RunGeometryTest(*s_engine, ZHLN::ValidationMode::Off);
        }
        auto isolated_02_clustered_lighting_stress() -> std::expected<void, ZHLN::ErrorCode> {
            if (!ZHLN::Test::ExpectTrue(static_cast<bool>(s_engine))) {
                return std::unexpected(RenderPerfTestError::EngineInitFailed);
            }
            return RunLightingTest(*s_engine, ZHLN::ValidationMode::Off);
        }
        auto isolated_03_gpu_particle_simulation_throughput() -> std::expected<void, ZHLN::ErrorCode> {
            if (!ZHLN::Test::ExpectTrue(static_cast<bool>(s_engine))) {
                return std::unexpected(RenderPerfTestError::EngineInitFailed);
            }
            return RunParticlesTest(*s_engine, ZHLN::ValidationMode::Off);
        }
        auto isolated_04_volumetric_fog_throughput() -> std::expected<void, ZHLN::ErrorCode> {
            if (!ZHLN::Test::ExpectTrue(static_cast<bool>(s_engine))) {
                return std::unexpected(RenderPerfTestError::EngineInitFailed);
            }
            return RunVolumetricsTest(*s_engine, ZHLN::ValidationMode::Off);
        }
        auto isolated_05_screen_space_decals_throughput() -> std::expected<void, ZHLN::ErrorCode> {
            if (!ZHLN::Test::ExpectTrue(static_cast<bool>(s_engine))) {
                return std::unexpected(RenderPerfTestError::EngineInitFailed);
            }
            return RunDecalsTest(*s_engine, ZHLN::ValidationMode::Off);
        }
        auto isolated_06_gui_rendering_composition_throughput() -> std::expected<void, ZHLN::ErrorCode> {
            if (!ZHLN::Test::ExpectTrue(static_cast<bool>(s_engine))) {
                return std::unexpected(RenderPerfTestError::EngineInitFailed);
            }
            return RunUITest(*s_engine, ZHLN::ValidationMode::Off);
        }
        auto isolated_07_post_processing_stack_throughput() -> std::expected<void, ZHLN::ErrorCode> {
            if (!ZHLN::Test::ExpectTrue(static_cast<bool>(s_engine))) {
                return std::unexpected(RenderPerfTestError::EngineInitFailed);
            }
            return RunPostProcessingTest(*s_engine, ZHLN::ValidationMode::Off);
        }
        auto isolated_08_hardware_ray_tracing_throughput() -> std::expected<void, ZHLN::ErrorCode> {
            if (!ZHLN::Test::ExpectTrue(static_cast<bool>(s_engine))) {
                return std::unexpected(RenderPerfTestError::EngineInitFailed);
            }
            return RunRayTracingTest(*s_engine, ZHLN::ValidationMode::Off);
        }
        auto unified_09_grand_master_ray_traced_benchmark() -> std::expected<void, ZHLN::ErrorCode> {
            if (!ZHLN::Test::ExpectTrue(static_cast<bool>(s_engine))) {
                return std::unexpected(RenderPerfTestError::EngineInitFailed);
            }
            return RunGrandMasterTest(*s_engine, ZHLN::ValidationMode::Off);
        }
    };
};

} // namespace

// ============================================================================
// Group Binary Entry Point
// ============================================================================
