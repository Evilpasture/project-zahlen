// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

// Alpha-blended materials skip the G-Buffer (IsForwardOnly / alphaMode 2) and
// composite in ForwardPass with SRC_ALPHA, ONE_MINUS_SRC_ALPHA. An opaque
// twin of the same geometry writes the G-Buffer and occludes whatever sits
// behind it. This suite is the difference between those two pipelines:
//
//   1. a cyan glass pane in front of a red wall still shows the wall;
//   2. the same pane with blending off hides the wall.
//
// CreateBox does not set DrawFlags::ExcludeFromTLAS the way prefab Instantiation
// does for alphaMode 2, so the glass mesh is patched after spawn. AA is off
// so a static scene stays static. Mesh shading is left alone (Hybrid).

#include <Zahlen/Math/Angles.hpp>
#include <Zahlen/Math/Vec4.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include "TestsFramework.hpp"
#include "helpers/TestScene.hpp"
#include "helpers/HeadlessEngineFixture.hpp"
#include "helpers/ImageTesting.hpp"
#include <Zahlen/Math/Camera.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/Core/Defer.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/Log.hpp>
#include <Zahlen/Render/CapturedFrame.hpp>
#include <Zahlen/Render/Types.hpp>
#include <array>
#include <cmath>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <vector>

enum class TransparentMaterialError : uint8_t {
    EngineInitFailed ZHLN_ANNOTATION(ZHLN::Description<"Failed to initialize the headless Engine for the transparent-material scene.">{}) = 1,
    MaterialCreationFailed ZHLN_ANNOTATION(ZHLN::Description<"CreateMaterial rejected the glass, the opaque twin, or the wall.">{}),
    CameraMissing ZHLN_ANNOTATION(ZHLN::Description<"The default scene left no main camera entity to pose the wall-and-pane shot from.">{}),
    CaptureFailed ZHLN_ANNOTATION(ZHLN::Description<"The rendered frame could not be read back.">{}),
    GlassHidTheWall ZHLN_ANNOTATION(ZHLN::Description<"A blended pane occluded the opaque surface behind it -- it is not compositing in ForwardPass.">{}),
    GlassDidNotTint ZHLN_ANNOTATION(ZHLN::Description<"The wall shows through the pane but the pane contributed no colour of its own.">{}),
    OpaqueTwinDidNotOcclude ZHLN_ANNOTATION(ZHLN::Description<"The non-blended twin of the pane still showed the wall -- both materials took the same path.">{}),
    TransmissionTextureIgnored ZHLN_ANNOTATION(ZHLN::Description<"Transmission-map R=0 and R=1 regions look the same.">{}),
    TransmissionMaskIgnored ZHLN_ANNOTATION(ZHLN::Description<"MASK=0 still covers the wall on a transmissive material.">{}),
    OccluderBleedThrough ZHLN_ANNOTATION(ZHLN::Description<"A transparent or masked-transmissive surface behind an opaque occluder bled through in front of it.">{}),
    LayerOrderWrong ZHLN_ANNOTATION(ZHLN::Description<"Overlapping transparent panes did not composite front-to-back according to depth.">{}),
    LayerOrderDependent ZHLN_ANNOTATION(ZHLN::Description<"Swapping spawn order of overlapping transparent panes changed the composited result.">{}),
};

namespace {

using ZHLN::Test::Image::NormalizedRect;
using ZHLN::Test::Image::SubRegionStats;

// Camera looks down -Z at the origin. The wall is a large slab at z = -1 so it
// still fills a strip of the frame beside the pane; the pane is a 1x1 slab at
// z = 0. The centre of the frame therefore looks through the pane at the wall,
// and a strip to the left of the pane still sees the wall with nothing in front.
constexpr NormalizedRect kThroughPane {.x0 = 0.42, .y0 = 0.42, .x1 = 0.58, .y1 = 0.58};
constexpr NormalizedRect kWallOnly {.x0 = 0.12, .y0 = 0.42, .x1 = 0.24, .y1 = 0.58};

const ZHLN::FVec4 kWallRed {1.0f, 0.05f, 0.05f, 1.0f};
const ZHLN::FVec4 kPaneCyan {0.05f, 0.85f, 0.95f, 0.40f};
const ZHLN::FVec4 kPaneOpaqueCyan {0.05f, 0.85f, 0.95f, 1.0f};

enum class PaneKind : uint8_t { None, Glass, Opaque };

enum class SceneBuild : uint8_t { Ok, Material, Camera };

[[nodiscard]] auto SpawnWallAndPane(ZHLN::IEngine& engine, PaneKind pane) -> SceneBuild {
    auto& registry = *engine.Entities();
    auto& renderCtx = *engine.Graphics();

    // fullBright, a black sky, and a sun down the camera's +Z axis: ForwardPass
    // still shades, and the sun keeps glass from compositing as an unlit black
    // film on top of the wall albedo.
    (void)ZHLN::Test::ExpectTrue(ZHLN::Test::Scene::PatchCaptureSettings(engine, [&](auto& capture) {
        capture.fullBright             = true;
        capture.screenSpaceReflections = false;
        capture.rayTracedReflections   = false;
        capture.postMode               = 0;
        capture.vignetteIntensity      = 0.0f;
        capture.glowIntensity          = 0.0f;
        capture.bloomStrength          = 0.0f;
        capture.skyZenith              = {0.0f, 0.0f, 0.0f, 1.0f};
        capture.skyHorizon             = {0.0f, 0.0f, 0.0f, 1.0f};
        capture.skyGround              = {0.0f, 0.0f, 0.0f, 1.0f};
    }));
    (void)ZHLN::Test::ExpectTrue(ZHLN::Test::Scene::AddSun(
        engine,
        {.position = ZHLN::FVec3 {0.0f, 0.0f, 8.0f}, .rotationDegrees = {0.0f, 0.0f, 0.0f}, .direction = {0.0f, 0.0f, 1.0f}}
    ) != ZHLN::Entity {});

    const auto wallMat = ZHLN::Test::Scene::MakeMat(renderCtx, kWallRed, 1.0f, 0.0f);
    if (!wallMat) {
        return SceneBuild::Material;
    }

    ZHLN::Test::Scene::AddBox(engine, {4.0f, 3.0f, 0.08f}, {0.0, 0.0, -1.0}, wallMat);

    if (pane != PaneKind::None) {
        const bool glass   = pane == PaneKind::Glass;
        const auto paneMat = ZHLN::Test::Scene::MakeMat(
            renderCtx,
            ZHLN::MaterialConfig {
                .baseColor   = glass ? kPaneCyan : kPaneOpaqueCyan,
                .metallic    = 0.0f,
                .roughness   = 0.15f,
                .alphaMode   = glass ? ZHLN::AlphaMode::Blend : ZHLN::AlphaMode::Opaque,
                .doubleSided = true
            }
        );
        if (!paneMat) {
            return SceneBuild::Material;
        }

        const ZHLN::Entity paneEnt = ZHLN::Test::Scene::AddBox(engine, {1.0f, 1.0f, 0.04f}, {0.0, 0.0, 0.0}, paneMat);
        if (glass) {
            registry.Patch<ZHLN::Components::MeshComponent>(paneEnt, [](auto& mesh) { mesh.flags |= ZHLN::DrawFlags::ExcludeFromTLAS; });
        }
    }

    const bool camOk = ZHLN::Test::Scene::PatchCamera(engine, [&](auto& cameraPose) {
        cameraPose.position     = ZHLN::FVec3 {0.0f, 0.0f, 5.0f};
        cameraPose.yaw = ZHLN::DegF {-90.0f};
        cameraPose.pitch = ZHLN::DegF {0.0f};
        cameraPose.fov = ZHLN::DegF {60.0f};
    });
    if (!ZHLN::Test::ExpectTrue(camOk)) {
        return SceneBuild::Camera;
    }
    return SceneBuild::Ok;
}

struct PaneMeasurement {
    SubRegionStats          through;
    SubRegionStats          wall;
    TransparentMaterialError error = TransparentMaterialError::CaptureFailed;
    bool                     valid = false;
};

[[nodiscard]] auto MeasurePane(PaneKind pane, std::string_view ppmPath) -> PaneMeasurement {
    PaneMeasurement out;
    const char*     name = pane == PaneKind::Glass ? "Headless Transparent Glass" :
                           pane == PaneKind::Opaque ? "Headless Transparent Opaque Twin" :
                                                      "Headless Transparent Wall Only";
    const auto engine = ZHLN::Test::Headless::AcquireEngine(name);
    if (!engine.Valid()) {
        out.error = TransparentMaterialError::EngineInitFailed;
        return out;
    }
    ZHLN::Test::Headless::DisableAA(*engine);
    if (const SceneBuild built = SpawnWallAndPane(*engine, pane); built != SceneBuild::Ok) {
        out.error = built == SceneBuild::Camera ? TransparentMaterialError::CameraMissing : TransparentMaterialError::MaterialCreationFailed;
        return out;
    }
    ZHLN::Test::Headless::TickFrames(*engine, 6);
    const auto frame = ZHLN::Test::Headless::Capture(*engine, ppmPath);
    if (!frame.Valid()) {
        out.error = TransparentMaterialError::CaptureFailed;
        return out;
    }
    out.through = ZHLN::Test::Image::MeasureSubRegion(frame, kThroughPane);
    out.wall    = ZHLN::Test::Image::MeasureSubRegion(frame, kWallOnly);
    out.valid   = true;
    return out;
}

// Camera at (0, 0, 5), fovY = 60 deg, looking down -Z (4:3 default 640x480,
// also valid at 16:9).
//   - White wall at z = -1.0 (halfExtents {6.0, 4.5, 0.08}).
//   - Left blue AlphaMode::Blend pane at z = 0.0, x in [-2.05, -0.05].
//   - Right red AlphaMode::Mask + Transmission pane at z = 0.0, x in [0.05, 2.05].
//     Top 25% of its mask texture has alpha = 0 so PSForwardCapture executes `discard`.
//   - Matte green opaque occluder at z = +1.0 covering y in [-2.0, 0.0] (bottom half).
[[nodiscard]] auto RunOpaqueOccluderTest(bool enableRT, const char* ppmPath) -> std::expected<void, ZHLN::Test::TestFailure> {
    const auto engine = ZHLN::Test::Headless::AcquireEngine(
        enableRT ? "Headless transparent occluder RT" : "Headless transparent occluder raster"
    );
    if (!engine.Valid()) {
        return std::unexpected(TransparentMaterialError::EngineInitFailed);
    }
    if (enableRT && !engine->Graphics()->GetDeviceInfo().rayTracingSupported) {
        ZHLN::Println("    [SKIP] No raytracing support on this device; skipping RT transparent occlusion check.");
        return {};
    }

    ZHLN::Test::Headless::DisableAA(*engine);
    auto& rc  = *engine->Graphics();
    auto& reg = *engine->Entities();

    const auto savedSettings = ZHLN::Test::Scene::CaptureSettingsOf(*engine);
    ZHLN::defer restoreSettings([&] {
        (void)ZHLN::Test::Scene::ApplyCaptureSettings(*engine, savedSettings);
    });

    (void)ZHLN::Test::ExpectTrue(ZHLN::Test::Scene::PatchCaptureSettings(*engine, [&](auto& capture) {
        capture.fullBright             = false;
        capture.screenSpaceReflections = false;
        capture.rayTracedReflections   = enableRT;
        capture.postMode               = 0;
        capture.ambientExposure        = 0.0f;
        capture.giIntensity            = 0.0f;
        capture.tonemapper             = 3;
        capture.vignetteIntensity      = 0.0f;
        capture.glowIntensity          = 0.0f;
        capture.bloomStrength          = 0.0f;
        capture.skyZenith              = {0.0f, 0.0f, 0.0f, 1.0f};
        capture.skyHorizon             = {0.0f, 0.0f, 0.0f, 1.0f};
        capture.skyGround              = {0.0f, 0.0f, 0.0f, 1.0f};
    }));
    const bool camOk = ZHLN::Test::Scene::PatchCamera(*engine, [&](auto& cameraPose) {
        cameraPose.position = ZHLN::FVec3 {0.0f, 0.0f, 5.0f};
        cameraPose.yaw      = ZHLN::DegF {-90.0f};
        cameraPose.pitch    = ZHLN::DegF {0.0f};
        cameraPose.fov      = ZHLN::DegF {60.0f};
    });
    if (!ZHLN::Test::ExpectTrue(camOk)) {
        return std::unexpected(TransparentMaterialError::CameraMissing);
    }

    constexpr uint32_t   side = 64;
    std::vector<uint8_t> maskPixels(side * side * 4u, 255u);
    for (uint32_t y = 0; y < side / 4u; ++y) {
        for (uint32_t x = 0; x < side; ++x) {
            maskPixels[(static_cast<size_t>(y) * side + x) * 4u + 3u] = 0u;
        }
    }
    const auto maskTex = ZHLN::Test::Scene::MakeTex(rc, {side, side}, std::as_bytes(std::span {maskPixels}), true);
    if (!maskTex.IsValid()) {
        return std::unexpected(TransparentMaterialError::MaterialCreationFailed);
    }
    ZHLN::defer _([&] {
        engine->ClearScene();
        rc.UnloadTexture(maskTex);
    });

    const auto wallMat = ZHLN::Test::Scene::MakeMat(rc, {1.0f, 1.0f, 1.0f, 1.0f}, 1.0f, 0.0f, {1.5f, 1.5f, 1.5f});
    const auto blendMat = ZHLN::Test::Scene::MakeMat(
        rc,
        ZHLN::MaterialConfig {
            .baseColor   = {0.02f, 0.05f, 1.0f, 0.80f},
            .emissive    = {0.0f, 0.0f, 1.5f},
            .metallic    = 0.0f,
            .roughness   = 0.15f,
            .alphaMode   = ZHLN::AlphaMode::Blend,
            .doubleSided = true,
        }
    );
    const auto maskedTransMat = ZHLN::Test::Scene::MakeMat(
        rc,
        ZHLN::MaterialConfig {
            .baseColor   = {1.0f, 0.05f, 0.05f, 1.0f},
            .emissive    = {1.5f, 0.0f, 0.0f},
            .metallic    = 0.0f,
            .roughness   = 0.05f,
            .alphaCutoff = 0.5f,
            .albedoMap   = maskTex,
            .alphaMode   = ZHLN::AlphaMode::Mask,
        },
        ZHLN::Material::Transmission {.transmissionFactor = 1.0f}
    );
    const auto occluderMat = ZHLN::Test::Scene::MakeMat(rc, {0.0f, 0.2f, 0.0f, 1.0f}, 1.0f, 0.0f, {0.0f, 0.8f, 0.0f});
    if (!wallMat || !blendMat || !maskedTransMat || !occluderMat) {
        return std::unexpected(TransparentMaterialError::MaterialCreationFailed);
    }

    ZHLN::Test::Scene::AddBox(*engine, {6.0f, 4.5f, 0.08f}, {0.0, 0.0, -1.0}, wallMat);
    const ZHLN::Entity leftPane = ZHLN::Test::Scene::AddBox(*engine, {1.0f, 1.5f, 0.02f}, {-1.05, 0.0, 0.0}, blendMat);
    reg.Patch<ZHLN::Components::MeshComponent>(leftPane, [](auto& mesh) { mesh.flags |= ZHLN::DrawFlags::ExcludeFromTLAS; });
    const ZHLN::Entity rightPane = ZHLN::Test::Scene::AddBox(*engine, {1.0f, 1.5f, 0.02f}, {1.05, 0.0, 0.0}, maskedTransMat);
    reg.Patch<ZHLN::Components::MeshComponent>(rightPane, [](auto& mesh) { mesh.flags |= ZHLN::DrawFlags::ExcludeFromTLAS; });
    ZHLN::Test::Scene::AddBox(*engine, {5.0f, 1.0f, 0.04f}, {0.0, -1.0, 1.0}, occluderMat);

    ZHLN::Test::Headless::TickFrames(*engine, 6);
    const auto frame = ZHLN::Test::Headless::Capture(*engine, ppmPath);
    if (!frame.Valid()) {
        return std::unexpected(TransparentMaterialError::CaptureFailed);
    }

    const auto unoccludedLeft  = ZHLN::Test::Image::MeasureSubRegion(frame, {.x0 = 0.32, .y0 = 0.39, .x1 = 0.42, .y1 = 0.45});
    const auto unoccludedRight = ZHLN::Test::Image::MeasureSubRegion(frame, {.x0 = 0.58, .y0 = 0.39, .x1 = 0.68, .y1 = 0.45});
    const auto occludedLeft    = ZHLN::Test::Image::MeasureSubRegion(frame, {.x0 = 0.32, .y0 = 0.58, .x1 = 0.42, .y1 = 0.66});
    const auto occludedRight   = ZHLN::Test::Image::MeasureSubRegion(frame, {.x0 = 0.58, .y0 = 0.58, .x1 = 0.68, .y1 = 0.66});
    const auto occluderOnly    = ZHLN::Test::Image::MeasureSubRegion(frame, {.x0 = 0.08, .y0 = 0.58, .x1 = 0.16, .y1 = 0.66});

    ZHLN::Println(
        "    [INFO] occluder ({}) control=({:.1f},{:.1f},{:.1f}) | openL=({:.1f},{:.1f},{:.1f}) occL=({:.1f},{:.1f},{:.1f}) | "
        "openR=({:.1f},{:.1f},{:.1f}) occR=({:.1f},{:.1f},{:.1f})",
        enableRT ? "RT" : "raster", occluderOnly.meanR, occluderOnly.meanG, occluderOnly.meanB,
        unoccludedLeft.meanR, unoccludedLeft.meanG, unoccludedLeft.meanB,
        occludedLeft.meanR, occludedLeft.meanG, occludedLeft.meanB,
        unoccludedRight.meanR, unoccludedRight.meanG, unoccludedRight.meanB,
        occludedRight.meanR, occludedRight.meanG, occludedRight.meanB
    );

    if (occluderOnly.meanG < 60.0 || occluderOnly.meanR > 25.0 || occluderOnly.meanB > 25.0) {
        return std::unexpected(TransparentMaterialError::CaptureFailed);
    }
    if (unoccludedLeft.meanB <= unoccludedLeft.meanG + 30.0 || unoccludedLeft.meanB <= unoccludedLeft.meanR + 30.0) {
        return std::unexpected(TransparentMaterialError::GlassDidNotTint);
    }
    if (unoccludedRight.meanR <= unoccludedRight.meanG + 30.0 || unoccludedRight.meanR <= unoccludedRight.meanB + 30.0) {
        return std::unexpected(TransparentMaterialError::TransmissionTextureIgnored);
    }

    const bool leftClean = std::abs(occludedLeft.meanB - occluderOnly.meanB) < 12.0 &&
                           std::abs(occludedLeft.meanG - occluderOnly.meanG) < 12.0 &&
                           occludedLeft.meanB < 25.0 && occludedLeft.meanG > occludedLeft.meanB + 40.0;
    const bool rightClean = std::abs(occludedRight.meanR - occluderOnly.meanR) < 12.0 &&
                            std::abs(occludedRight.meanG - occluderOnly.meanG) < 12.0 &&
                            occludedRight.meanR < 25.0 && occludedRight.meanG > occludedRight.meanR + 40.0;
    if (!leftClean || !rightClean) {
        return std::unexpected(TransparentMaterialError::OccluderBleedThrough);
    }

    return {};
}

[[nodiscard]] auto MeasureLayeredPanes(bool redInFront, bool spawnFrontFirst, const char* ppmPath) -> std::expected<SubRegionStats, ZHLN::Test::TestFailure> {
    const auto engine = ZHLN::Test::Headless::AcquireEngine("Headless layered transparent");
    if (!engine.Valid()) {
        return std::unexpected(TransparentMaterialError::EngineInitFailed);
    }
    ZHLN::Test::Headless::DisableAA(*engine);
    auto& rc  = *engine->Graphics();
    auto& reg = *engine->Entities();

    const auto savedSettings = ZHLN::Test::Scene::CaptureSettingsOf(*engine);
    ZHLN::defer _([&] {
        engine->ClearScene();
        (void)ZHLN::Test::Scene::ApplyCaptureSettings(*engine, savedSettings);
    });

    (void)ZHLN::Test::ExpectTrue(ZHLN::Test::Scene::PatchCaptureSettings(*engine, [&](auto& capture) {
        capture.fullBright             = true;
        capture.screenSpaceReflections = false;
        capture.rayTracedReflections   = false;
        capture.postMode               = 0;
        capture.tonemapper             = 3;
        capture.vignetteIntensity      = 0.0f;
        capture.glowIntensity          = 0.0f;
        capture.bloomStrength          = 0.0f;
        capture.skyZenith              = {0.0f, 0.0f, 0.0f, 1.0f};
        capture.skyHorizon             = {0.0f, 0.0f, 0.0f, 1.0f};
        capture.skyGround              = {0.0f, 0.0f, 0.0f, 1.0f};
    }));
    const bool camOk = ZHLN::Test::Scene::PatchCamera(*engine, [&](auto& cameraPose) {
        cameraPose.position = ZHLN::FVec3 {0.0f, 0.0f, 5.0f};
        cameraPose.yaw      = ZHLN::DegF {-90.0f};
        cameraPose.pitch    = ZHLN::DegF {0.0f};
        cameraPose.fov      = ZHLN::DegF {60.0f};
    });
    if (!ZHLN::Test::ExpectTrue(camOk)) {
        return std::unexpected(TransparentMaterialError::CameraMissing);
    }

    const auto wallMat = ZHLN::Test::Scene::MakeMat(rc, {0.5f, 0.5f, 0.5f, 1.0f}, 1.0f, 0.0f);
    const auto redMat = ZHLN::Test::Scene::MakeMat(
        rc,
        ZHLN::MaterialConfig {
            .baseColor   = {0.95f, 0.05f, 0.05f, 0.70f},
            .metallic    = 0.0f,
            .roughness   = 0.15f,
            .alphaMode   = ZHLN::AlphaMode::Blend,
            .doubleSided = true,
        }
    );
    const auto blueMat = ZHLN::Test::Scene::MakeMat(
        rc,
        ZHLN::MaterialConfig {
            .baseColor   = {0.05f, 0.05f, 0.95f, 0.70f},
            .metallic    = 0.0f,
            .roughness   = 0.15f,
            .alphaMode   = ZHLN::AlphaMode::Blend,
            .doubleSided = true,
        }
    );
    if (!wallMat || !redMat || !blueMat) {
        return std::unexpected(TransparentMaterialError::MaterialCreationFailed);
    }

    ZHLN::Test::Scene::AddBox(*engine, {4.0f, 3.0f, 0.08f}, {0.0, 0.0, -1.0}, wallMat);

    const auto spawnPane = [&](ZHLN::MaterialID mat, double z) {
        const ZHLN::Entity ent = ZHLN::Test::Scene::AddBox(*engine, {1.2f, 1.2f, 0.02f}, {0.0, 0.0, z}, mat);
        reg.Patch<ZHLN::Components::MeshComponent>(ent, [](auto& mesh) { mesh.flags |= ZHLN::DrawFlags::ExcludeFromTLAS; });
    };

    const ZHLN::MaterialID frontMat = redInFront ? redMat : blueMat;
    const ZHLN::MaterialID backMat  = redInFront ? blueMat : redMat;
    if (spawnFrontFirst) {
        spawnPane(frontMat, 0.5);
        spawnPane(backMat, 0.0);
    } else {
        spawnPane(backMat, 0.0);
        spawnPane(frontMat, 0.5);
    }

    ZHLN::Test::Headless::TickFrames(*engine, 6);
    const auto frame = ZHLN::Test::Headless::Capture(*engine, ppmPath);
    if (!frame.Valid()) {
        return std::unexpected(TransparentMaterialError::CaptureFailed);
    }

    return ZHLN::Test::Image::MeasureSubRegion(frame, kThroughPane);
}

} // namespace

namespace {

struct TransparentMaterialsTestSuite {
    TransparentMaterialsTestSuite() {
        ZHLN::Test::Headless::BeginSession();
    }

    ~TransparentMaterialsTestSuite() {
        ZHLN::Test::Headless::EndSession();
    }

    struct Tests {
        // Blended glass composites over the wall; the opaque twin occludes it.
        //
        // Three frames of the same camera and wall, differing only in the pane:
        // none, alpha-blended cyan, and an opaque cyan twin. The through-pane
        // window has to stay redder than the opaque-twin frame (the wall is
        // showing through) and pick up cyan relative to the no-pane frame (the
        // glass contributed). The opaque twin has to flip that window to cyan
        // and drop the red, which is what proves the two materials did not take
        // the same draw path.
        std::expected<void, ZHLN::Test::TestFailure> glass_composites_over_the_wall_opaque_occludes() {
            const PaneMeasurement clear  = MeasurePane(PaneKind::None, "transparent_wall.ppm");
            const PaneMeasurement glass  = MeasurePane(PaneKind::Glass, "transparent_glass.ppm");
            const PaneMeasurement opaque = MeasurePane(PaneKind::Opaque, "transparent_opaque.ppm");
            if (!clear.valid) {
                return std::unexpected(clear.error);
            }
            if (!glass.valid) {
                return std::unexpected(glass.error);
            }
            if (!opaque.valid) {
                return std::unexpected(opaque.error);
            }

            ZHLN::Println(
                "    [INFO] wall-only  through meanRGB=({:.1f}, {:.1f}, {:.1f}) red={} | side meanRGB=({:.1f}, {:.1f}, {:.1f})",
                clear.through.meanR, clear.through.meanG, clear.through.meanB, clear.through.dominantRed, clear.wall.meanR, clear.wall.meanG, clear.wall.meanB
            );
            ZHLN::Println(
                "    [INFO] glass      through meanRGB=({:.1f}, {:.1f}, {:.1f}) red={} cyan={} | side meanRGB=({:.1f}, {:.1f}, {:.1f})",
                glass.through.meanR, glass.through.meanG, glass.through.meanB, glass.through.dominantRed, glass.through.cyanMix, glass.wall.meanR,
                glass.wall.meanG, glass.wall.meanB
            );
            ZHLN::Println(
                "    [INFO] opaque twin through meanRGB=({:.1f}, {:.1f}, {:.1f}) red={} cyan={}", opaque.through.meanR, opaque.through.meanG,
                opaque.through.meanB, opaque.through.dominantRed, opaque.through.cyanMix
            );

            // The uncovered wall strip is the same in every frame, so a
            // difference in the through-pane window cannot be a lighting or
            // exposure drift.
            if (clear.wall.meanR < 40.0 || glass.wall.meanR < 40.0) {
                return std::unexpected(TransparentMaterialError::CaptureFailed);
            }

            // 1. Glass does not hide the wall: the through-pane window keeps
            //    more red than the opaque-twin frame of the same geometry.
            const bool wallShowsThrough = glass.through.meanR > opaque.through.meanR + 15.0 && glass.through.meanR > 20.0;
            if (!wallShowsThrough) {
                return std::unexpected(TransparentMaterialError::GlassHidTheWall);
            }

            // 2. Glass is not a no-op: it lifts green/blue relative to the
            //    uncovered wall.
            const bool paneTints = glass.through.meanG > clear.through.meanG + 8.0 && glass.through.meanB > clear.through.meanB + 8.0;
            if (!paneTints) {
                return std::unexpected(TransparentMaterialError::GlassDidNotTint);
            }

            // 3. The opaque twin of the same pane hides the wall: cyan wins,
            //    red collapses.
            const bool twinOccludes = opaque.through.meanG > opaque.through.meanR + 15.0 && opaque.through.meanB > opaque.through.meanR + 15.0 &&
                                      opaque.through.meanR + 25.0 < clear.through.meanR;
            if (!twinOccludes) {
                return std::unexpected(TransparentMaterialError::OpaqueTwinDidNotOcclude);
            }

            return {};
        }

        // Reproduce TransmissionTest's two independent masks on one pane:
        // baseColor alpha=0 removes the surface (top half), while transmission
        // R=0 leaves a present, opaque surface (bottom-left). R=1 transmits the
        // bright wall (bottom-right). This exercises draw routing, the packed
        // instance parameters, shader sampling, and masked depth writes.
        std::expected<void, ZHLN::Test::TestFailure> masked_transmission_and_texture_are_independent() {
            const auto engine = ZHLN::Test::Headless::AcquireEngine("Headless masked transmission");
            if (!engine.Valid()) return std::unexpected(TransparentMaterialError::EngineInitFailed);
            ZHLN::Test::Headless::DisableAA(*engine);
            auto& rc = *engine->Graphics();
            auto& reg = *engine->Entities();

            (void)ZHLN::Test::ExpectTrue(ZHLN::Test::Scene::PatchCaptureSettings(*engine, [&](auto& capture) {
                capture.fullBright             = false;
                capture.screenSpaceReflections = false;
                capture.rayTracedReflections   = false;
                capture.postMode               = 0;
                capture.ambientExposure        = 1.0f;
                capture.tonemapper             = 3;
                capture.vignetteIntensity      = 0.0f;
                capture.glowIntensity          = 0.0f;
                capture.bloomStrength          = 0.0f;
            }));
            const bool camOk = ZHLN::Test::Scene::PatchCamera(*engine, [&](auto& cameraPose) {
                cameraPose.position     = ZHLN::FVec3 {0.0f, 0.0f, 5.0f};
                cameraPose.yaw = ZHLN::DegF {-90.0f};
                cameraPose.pitch = ZHLN::DegF {0.0f};
                cameraPose.fov = ZHLN::DegF {60.0f};
            });
            if (!ZHLN::Test::ExpectTrue(camOk)) {
                return std::unexpected(ZHLN::Test::TestFrameworkError::AssertionFailed);
            }

            constexpr uint32_t side = 64;
            std::vector<uint8_t> maskPixels(side * side * 4u, 255u);
            std::vector<uint8_t> transmissionPixels(side * side * 4u, 255u);
            for (uint32_t y = 0; y < side; ++y) {
                for (uint32_t x = 0; x < side; ++x) {
                    const size_t pixel = (static_cast<size_t>(y) * side + x) * 4u;
                    maskPixels[pixel + 3] = y < side / 2 ? 0u : 255u;
                    transmissionPixels[pixel] = x < side / 2 ? 0u : 255u;
                }
            }
            const auto mask         = ZHLN::Test::Scene::MakeTex(rc, {side, side}, std::as_bytes(std::span {maskPixels}), true);
            const auto transmission = ZHLN::Test::Scene::MakeTex(rc, {side, side}, std::as_bytes(std::span {transmissionPixels}), false);
            if (!mask.IsValid() || !transmission.IsValid()) {
                if (mask.IsValid()) rc.UnloadTexture(mask);
                if (transmission.IsValid()) rc.UnloadTexture(transmission);
                return std::unexpected(TransparentMaterialError::MaterialCreationFailed);
            }
            ZHLN::defer _([&] {
                engine->ClearScene();
                rc.UnloadTexture(mask);
                rc.UnloadTexture(transmission);
            });

            const auto wallMat = ZHLN::Test::Scene::MakeMat(rc, {1.0f, 1.0f, 1.0f, 1.0f}, 1.0f, 0.0f, {2.0f, 2.0f, 2.0f});
            const auto paneMat = ZHLN::Test::Scene::MakeMat(
                rc,
                ZHLN::MaterialConfig {
                    .baseColor   = {1.0f, 1.0f, 1.0f, 1.0f},
                    .metallic    = 0.0f,
                    .roughness   = 0.05f,
                    .alphaCutoff = 0.5f,
                    .albedoMap   = mask,
                    .alphaMode   = ZHLN::AlphaMode::Mask
                },
                ZHLN::Material::Transmission {.transmissionMap = transmission, .transmissionFactor = 1.0f}
            );
            if (!wallMat || !paneMat) {
                return std::unexpected(TransparentMaterialError::MaterialCreationFailed);
            }
            ZHLN::Test::Scene::AddBox(*engine, {4.0f, 3.0f, 0.04f}, {0.0, 0.0, -1.0}, wallMat);
            const ZHLN::Entity pane = ZHLN::Test::Scene::AddBox(*engine, {1.0f, 1.0f, 0.02f}, {0.0, 0.0, 0.0}, paneMat);
            reg.Patch<ZHLN::Components::MeshComponent>(pane, [](auto& mesh) { mesh.flags |= ZHLN::DrawFlags::ExcludeFromTLAS; });
            ZHLN::Test::Headless::TickFrames(*engine, 6);
            const auto frame = ZHLN::Test::Headless::Capture(*engine, "masked_transmission.ppm");
            if (!frame.Valid()) return std::unexpected(TransparentMaterialError::CaptureFailed);

            const auto hole = ZHLN::Test::Image::MeasureSubRegion(frame, {.x0 = 0.42, .y0 = 0.40, .x1 = 0.46, .y1 = 0.44});
            const auto opaque = ZHLN::Test::Image::MeasureSubRegion(frame, {.x0 = 0.42, .y0 = 0.56, .x1 = 0.46, .y1 = 0.60});
            const auto clear = ZHLN::Test::Image::MeasureSubRegion(frame, {.x0 = 0.54, .y0 = 0.56, .x1 = 0.58, .y1 = 0.60});
            ZHLN::Println("    [INFO] masked transmission meanR: hole={:.1f}, opaque={:.1f}, transmitted={:.1f}",
                          hole.meanR, opaque.meanR, clear.meanR);
            if (hole.meanR < opaque.meanR + 18.0) return std::unexpected(TransparentMaterialError::TransmissionMaskIgnored);
            if (clear.meanR < opaque.meanR + 18.0) return std::unexpected(TransparentMaterialError::TransmissionTextureIgnored);
            return {};
        }

        // An opaque occluder in front of both an alpha-blended pane and a
        // masked-transmissive pane (the exact PSForwardCapture discard+atomics
        // path) must completely hide them on the raster resolve path.
        std::expected<void, ZHLN::Test::TestFailure> opaque_occluder_hides_transparent_panes_raster() {
            return RunOpaqueOccluderTest(false, "transparent_occluder_raster.ppm");
        }

        // Same foreground-occluder invariant on the ray-traced resolve path
        // (fullBright = false, rayTracedReflections = true).
        std::expected<void, ZHLN::Test::TestFailure> opaque_occluder_hides_transparent_panes_rt() {
            return RunOpaqueOccluderTest(true, "transparent_occluder_rt.ppm");
        }

        // Two overlapping double-sided blended slabs (4 A-buffer layers) must
        // composite front-to-back identically regardless of spawn order, and
        // flip dominant hue when their depths are swapped.
        std::expected<void, ZHLN::Test::TestFailure> layered_transparent_panes_sort_front_to_back() {
            const auto redFrontBackFirst  = MeasureLayeredPanes(true, false, "transparent_layered_rf_bf.ppm");
            if (!redFrontBackFirst) return std::unexpected(redFrontBackFirst.error());
            const auto redFrontFrontFirst = MeasureLayeredPanes(true, true, "transparent_layered_rf_ff.ppm");
            if (!redFrontFrontFirst) return std::unexpected(redFrontFrontFirst.error());
            const auto blueFront          = MeasureLayeredPanes(false, false, "transparent_layered_bf.ppm");
            if (!blueFront) return std::unexpected(blueFront.error());

            ZHLN::Println(
                "    [INFO] layered redFront(backFirst)=({:.1f},{:.1f},{:.1f}) redFront(frontFirst)=({:.1f},{:.1f},{:.1f}) "
                "blueFront=({:.1f},{:.1f},{:.1f})",
                redFrontBackFirst->meanR, redFrontBackFirst->meanG, redFrontBackFirst->meanB,
                redFrontFrontFirst->meanR, redFrontFrontFirst->meanG, redFrontFrontFirst->meanB,
                blueFront->meanR, blueFront->meanG, blueFront->meanB
            );

            if (redFrontBackFirst->meanR <= redFrontBackFirst->meanB + 25.0 ||
                redFrontFrontFirst->meanR <= redFrontFrontFirst->meanB + 25.0 ||
                blueFront->meanB <= blueFront->meanR + 25.0) {
                return std::unexpected(TransparentMaterialError::LayerOrderWrong);
            }

            const bool orderIndependent = std::abs(redFrontBackFirst->meanR - redFrontFrontFirst->meanR) <= 4.0 &&
                                          std::abs(redFrontBackFirst->meanG - redFrontFrontFirst->meanG) <= 4.0 &&
                                          std::abs(redFrontBackFirst->meanB - redFrontFrontFirst->meanB) <= 4.0;
            if (!orderIndependent) {
                return std::unexpected(TransparentMaterialError::LayerOrderDependent);
            }

            return {};
        }
    };
};

} // namespace
