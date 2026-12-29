// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

// The editor composes the 3D view into the centre column between its panels
// through RenderContext::SetViewport -- a fixed-function viewport + scissor on
// the scene passes. This suite renders a known red box into two different
// bands of the same framebuffer and asserts, on the read-back pixels:
//
//   * containment: the scene never rasterizes outside the requested band;
//   * presence:    the box actually renders inside each band;
//   * aspect:      for a correct projection the object's pixel size depends
//     only on the viewport HEIGHT (horizontal NDC spans scale with 1/aspect,
//     which a proportionally wider band exactly compensates). A projection
//     built from the wrong aspect -- the "stretched scene" bug class --
//     breaks the width equality between the two bands;
//   * centring:    the box sits on the camera axis, so its pixel bbox must be
//     centred in each band.
//
// The subject is a saturated red material under fullBright, so the mask is a
// colour test and every background/tone-map concern cancels out.

#include <Zahlen/Math/Angles.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include "TestsFramework.hpp"
#include "helpers/TestScene.hpp"
#include "helpers/HeadlessEngineFixture.hpp"
#include "helpers/TargetCameraFixture.hpp"
#include <Zahlen/Math/Camera.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/Log.hpp>
#include <Zahlen/Render/CapturedFrame.hpp>
#include <Zahlen/Math/Geometry2D.hpp>
#include <Zahlen/Render/GraphicsSettings.hpp>
#include <cmath>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <vector>

enum class ViewportSubregionError : uint8_t {
    EngineInitFailed  ZHLN_ANNOTATION(ZHLN::Description<"Failed to initialize headless Engine context for the viewport subregion test."> {}) = 1,
    NoCameraFound     ZHLN_ANNOTATION(ZHLN::Description<"No camera entity was created for the viewport subregion scenario."> {}),
    CaptureFailed     ZHLN_ANNOTATION(ZHLN::Description<"RenderContext::CaptureFrame failed for one of the two band captures."> {}),
    RenderOutputBlank ZHLN_ANNOTATION(ZHLN::Description<"A captured band frame came back with an unusable pixel buffer."> {}),
    SubjectMissing    ZHLN_ANNOTATION(ZHLN::Description<"The red subject did not render inside a band."> {}),
    SceneLeaked       ZHLN_ANNOTATION(ZHLN::Description<"Scene pixels rasterized outside the requested viewport band."> {}),
    AspectWrong ZHLN_ANNOTATION(ZHLN::Description<"The subject's pixel size changed with band width: the projection aspect does not follow the viewport."> {}),
    NotCentered ZHLN_ANNOTATION(ZHLN::Description<"The subject is not centred in its band."> {}),
};

namespace {

using RgbImage = ZHLN::Test::Image::RgbImage;

[[nodiscard]] auto IsRed(const RgbImage& img, int x, int y) -> bool {
    const size_t  i = (static_cast<size_t>(y) * static_cast<size_t>(img.width) + static_cast<size_t>(x)) * 3u;
    const uint8_t r = img.rgb[i + 0];
    const uint8_t g = img.rgb[i + 1];
    const uint8_t b = img.rgb[i + 2];
    return r > 160 && g < 60 && b < 60;
}

struct Band {
    uint32_t x = 0;
    uint32_t w = 0;
};

struct BBox {
    int minX = -1;
    int maxX = -2;
    int minY = -1;
    int maxY = -2;
    int count = 0;

    [[nodiscard]] auto width() const -> int { return maxX - minX + 1; }
    [[nodiscard]] auto height() const -> int { return maxY - minY + 1; }
    [[nodiscard]] auto centerX() const -> int { return (minX + maxX) / 2; }
};

// Bbox of the red subject restricted to the band's columns.
[[nodiscard]] auto RedBBoxIn(const RgbImage& img, const Band& band) -> BBox {
    BBox bb;
    for (int y = 0; y < img.height; ++y) {
        for (int x = int(band.x); x < int(band.x + band.w); ++x) {
            if (IsRed(img, x, y)) {
                if (bb.count == 0) {
                    bb.minX = bb.maxX = x;
                    bb.minY = bb.maxY = y;
                }
                bb.minX = std::min(bb.minX, x);
                bb.maxX = std::max(bb.maxX, x);
                bb.minY = std::min(bb.minY, y);
                bb.maxY = std::max(bb.maxY, y);
                ++bb.count;
            }
        }
    }
    return bb;
}

// Red pixels anywhere outside the band's columns: a fixed-function viewport
// violation.
[[nodiscard]] auto RedOutside(const RgbImage& img, const Band& band) -> int {
    int leaked = 0;
    for (int y = 0; y < img.height; ++y) {
        for (int x = 0; x < img.width; ++x) {
            if (x >= int(band.x) && x < int(band.x + band.w)) {
                continue;
            }
            if (IsRed(img, x, y)) {
                ++leaked;
            }
        }
    }
    return leaked;
}

void DisableJitterVignetteAndTargetDrive(ZHLN::IEngine& engine) {
    auto& reg = *engine.Entities();
    for (ZHLN::Entity camEnt: reg.EntitiesWith<ZHLN::Components::MainCameraTagComponent>()) {
        // The test drives the main camera through the registry; the target-orbit lerp
        // would fight it. The rig component is an extras component
        // (extensions/Camera); removing it is inert when no sibling suite
        // installed the rig, and when the rig is present its frame step
        // re-seeds the boot default -- a Null target that takes no drive anyway.
        reg.Detach<ZHLN::CameraRig::TargetComponent>(camEnt);
    }
    // AA off so the static scene is actually static.
    (void)ZHLN::Test::ExpectTrue(ZHLN::Test::Scene::PatchCaptureSettings(engine, [&](auto& capture) {
        capture.antialiasing           = false;
        capture.fullBright             = true;
        capture.screenSpaceReflections = false;
        capture.rayTracedReflections   = false;
        capture.vignetteIntensity      = 0.0f;
        capture.bloomStrength          = 0.0f;
    }));
}

} // namespace

namespace {

struct ViewportSubregionTestSuite {
    ViewportSubregionTestSuite() {
        ZHLN::Test::Headless::BeginSession();
    }

    ~ViewportSubregionTestSuite() {
        ZHLN::Test::Headless::EndSession();
    }

    struct Tests {
        std::expected<void, ZHLN::Test::TestFailure> pooled_scene_reset_restores_graphics_settings() {
            const auto engine = ZHLN::Test::Headless::AcquireEngine("Headless Settings Reset", 320, 240);
            if (!engine.Valid()) {
                return std::unexpected(ViewportSubregionError::EngineInitFailed);
            }
            (void)ZHLN::Test::ExpectTrue(ZHLN::Test::Scene::PatchCaptureSettings(*engine, [&](auto& capture) {
                capture.antialiasing    = false;
                capture.fullBright      = true;
                capture.exposure        = 3.0f;
                capture.ambientExposure = 7.0f;
            }));
            auto readLiveSettings = [&]() -> ZHLN::GraphicsSettings {
                ZHLN::GraphicsSettings out {};
                if (const auto snapshot = engine->Graphics()->SnapshotSettingsView()) {
                    const ZHLN::COM::Span<const ZHLN::SettingEntry> items = snapshot->Items();
                    if (!items.empty()) {
                        (void)ZHLN::UnpackSliceSettings(out, std::span<const ZHLN::SettingEntry>(items.data(), items.size()));
                    }
                }
                return out;
            };
            ZHLN::Test::ExpectFalse(readLiveSettings().ConfigEquals(ZHLN::GraphicsSettings {}));
            ZHLN::Test::Headless::ResetScene(*engine);
            ZHLN::Test::ExpectTrue(readLiveSettings().ConfigEquals(ZHLN::GraphicsSettings {}));
            return {};
        }

        std::expected<void, ZHLN::Test::TestFailure> scene_stays_in_its_band_and_keeps_aspect() {
            const auto engine = ZHLN::Test::Headless::AcquireEngine("Headless Viewport Subregion", 960, 540);
            if (!engine.Valid()) {
                return std::unexpected(ViewportSubregionError::EngineInitFailed);
            }

            auto& reg = *engine->Entities();
            auto& rc = *engine->Graphics();

            // The engine is pooled across suites; whatever band this test
            // leaves set must not leak into the next suite's captures.
            struct ViewportRestore {
                ZHLN::IGraphicsDevice& rc;
                ZHLN::ViewportRect   full;
                ~ViewportRestore() { rc.SetViewport(full); }
            } restore {rc, rc.Viewport()};

            DisableJitterVignetteAndTargetDrive(*engine);

            const auto mainCams = reg.EntitiesWith<ZHLN::Components::MainCameraTagComponent>();
            if (!ZHLN::Test::ExpectTrue(!mainCams.empty())) {
                return std::unexpected(ViewportSubregionError::NoCameraFound);
            }

            const bool camOk = ZHLN::Test::Scene::PatchCamera(*engine, [&](auto& cameraPose) {
                cameraPose.position     = ZHLN::FVec3 {0.0f, 0.0f, 4.0f};
                cameraPose.yaw = ZHLN::DegF {-90.0f};
                cameraPose.pitch = ZHLN::DegF {0.0f};
            });
            if (!ZHLN::Test::ExpectTrue(camOk)) {
                return std::unexpected(ZHLN::Test::TestFrameworkError::AssertionFailed);
            }

            const auto mat = ZHLN::Test::Scene::MakeMat(rc, {1.0f, 0.0f, 0.0f, 1.0f}, 0.5f, 0.0f);
            if (!mat) {
                return std::unexpected(ViewportSubregionError::EngineInitFailed);
            }
            const ZHLN::Entity box = ZHLN::Test::Scene::AddBox(*engine, ZHLN::FVec3::Splat(0.5f), {0.0, 0.0, 0.0}, mat);
            ZHLN::Test::ExpectTrue(reg.IsAlive(box));

            // The engine is pooled across suites; force one target recreate so
            // the measurement starts from cleared targets instead of whatever
            // the previous suite left in colour/history buffers.
            rc.SetResolution(ZHLN::Extent2D {.width = 960, .height = 540});
            ZHLN::Test::Headless::TickFrames(*engine, 2);

            // Two bands, same height, different widths: with a correct aspect
            // chain the subject's pixel bbox is identical in both.
            const uint32_t H     = 540;
            const Band     bandA {320, 320};
            const Band     bandB {160, 640};

            auto renderBand = [&](const Band& band, std::string_view ppmPath) -> std::expected<RgbImage, ZHLN::Test::TestFailure> {
                rc.SetViewport(ZHLN::ViewportRect {.x = band.x, .y = 0, .width = band.w, .height = H});
                ZHLN::Test::Headless::TickFrames(*engine, 3);
                ZHLN::Screenshot::CaptureBuffer capBuf;
                const auto captured = capBuf.Read(rc, ZHLN::Extent2D {.width = 960u, .height = H});
                if (!captured.has_value() || *captured == nullptr) {
                    return std::unexpected(ViewportSubregionError::CaptureFailed);
                }
                const RgbImage image = ZHLN::Test::Headless::ToRgbImage(**captured);
                if (!image.Valid()) {
                    return std::unexpected(ViewportSubregionError::RenderOutputBlank);
                }
                ZHLN::Test::Image::WritePPM(ppmPath, image);
                return image;
            };

            auto aRes = renderBand(bandA, "viewport_band_a.ppm");
            if (!aRes) {
                return std::unexpected(aRes.error());
            }
            auto bRes = renderBand(bandB, "viewport_band_b.ppm");
            if (!bRes) {
                return std::unexpected(bRes.error());
            }
            const RgbImage& a = *aRes;
            const RgbImage& b = *bRes;

            const int leakedA = RedOutside(a, bandA);
            const int leakedB = RedOutside(b, bandB);
            ZHLN::Test::ExpectEq(leakedA, 0);
            ZHLN::Test::ExpectEq(leakedB, 0);
            if (leakedA != 0 || leakedB != 0) {
                return std::unexpected(ViewportSubregionError::SceneLeaked);
            }

            const BBox ba = RedBBoxIn(a, bandA);
            const BBox bb = RedBBoxIn(b, bandB);
            ZHLN::Test::ExpectGt(ba.count, 200) && ZHLN::Test::ExpectGt(bb.count, 200);
            if (ba.count <= 200 || bb.count <= 200) {
                return std::unexpected(ViewportSubregionError::SubjectMissing);
            }

            ZHLN::Println(
                "    band A (x={} w={}): subject {}x{} px at ({},{}), {} px | band B (x={} w={}): {}x{} px at ({},{}), {} px",
                bandA.x, bandA.w, ba.width(), ba.height(), ba.minX, ba.minY, ba.count, bandB.x, bandB.w, bb.width(), bb.height(), bb.minX, bb.minY, bb.count
            );

            ZHLN::Test::ExpectLe(std::abs(ba.width() - bb.width()), 4) && ZHLN::Test::ExpectLe(std::abs(ba.height() - bb.height()), 4);
            if (std::abs(ba.width() - bb.width()) > 4 || std::abs(ba.height() - bb.height()) > 4) {
                return std::unexpected(ViewportSubregionError::AspectWrong);
            }

            const int centreA = int(bandA.x + bandA.w / 2);
            const int centreB = int(bandB.x + bandB.w / 2);
            ZHLN::Test::ExpectLe(std::abs(ba.centerX() - centreA), 4) && ZHLN::Test::ExpectLe(std::abs(bb.centerX() - centreB), 4);
            if (std::abs(ba.centerX() - centreA) > 4 || std::abs(bb.centerX() - centreB) > 4) {
                return std::unexpected(ViewportSubregionError::NotCentered);
            }

            return {};
        }
    };
};

} // namespace
