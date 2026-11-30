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
#include "helpers/HeadlessEngineFixture.hpp"
#include "helpers/ImageTesting.hpp"
#include <Zahlen/Math/Camera.hpp>
#include <Zahlen/ECS/Components.hpp>
#include <Zahlen/Core/Defer.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/Log.hpp>
#include <Zahlen/Render/CapturedFrame.hpp>
#include <Zahlen/Render/GpuEnums.hpp>
#include <Zahlen/Render/Types.hpp>
#include <array>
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

[[nodiscard]] auto SpawnWallAndPane(ZHLN::COM::IEngine& engine, PaneKind pane) -> SceneBuild {
    auto& registry = *engine.Entities();
    auto& renderCtx = *engine.Graphics();

    (void)engine.Graphics()->PatchSettings([](auto& gfx) {
        gfx.environment.fullBright       = 1;
        gfx.post.vignetteIntensity       = 0.0f;
        gfx.post.glowIntensity           = 0.0f;
        gfx.post.bloomStrength           = 0.0f;
        gfx.post.enableSSR               = 0;
        gfx.rayTracing.enableReflections = false;
        gfx.post.mode                    = 0;
        gfx.environment.skyZenith = {0.0f, 0.0f, 0.0f, 1.0f};
        gfx.environment.skyHorizon = {0.0f, 0.0f, 0.0f, 1.0f};
        gfx.environment.skyGround = {0.0f, 0.0f, 0.0f, 1.0f};
    });

    // ForwardPass still shades; a sun on the camera-facing +Z faces keeps the
    // glass from compositing as an unlit black film on top of the wall albedo.
    const ZHLN::Entity sun = registry.Spawn();
    registry.AttachMany(
        sun, ZHLN::Components::TransformComponent {.position = ZHLN::FVec3{0.0f, 0.0f, 8.0f}},
        ZHLN::Components::LightComponent {
            .type = ZHLN::LightType::Sun, .color = ZHLN::FVec3{1.0f, 1.0f, 1.0f}, .intensity = 220.0f, .direction = ZHLN::FVec3{0.0f, 0.0f, 1.0f}
        }
    );

    const auto wallMat = renderCtx.CreateMaterial(ZHLN::COM::MaterialConfig {.baseColor = kWallRed, .metallic = 0.0f, .roughness = 1.0f});
    if (!wallMat.HasValue()) {
        return SceneBuild::Material;
    }

    (void)engine.Assets()->SpawnBox(
        {4.0f, 3.0f, 0.08f},
        ZHLN::COM::SpawnPose {.position = {0.0, 0.0, -1.0}},
        *wallMat
    );

    if (pane != PaneKind::None) {
        const bool glass = pane == PaneKind::Glass;
        const auto paneMat = renderCtx.CreateMaterial(
            ZHLN::COM::MaterialConfig {
                .baseColor   = glass ? kPaneCyan : kPaneOpaqueCyan,
                .metallic    = 0.0f,
                .roughness   = 0.15f,
                .alphaMode   = glass ? 2u : 0u,
                .doubleSided = true,
                .alphaBlend  = glass
            }
        );
        if (!paneMat.HasValue()) {
            return SceneBuild::Material;
        }
        const auto queriedPane = renderCtx.FindMaterial(*paneMat);
        if (!queriedPane.HasValue() || (glass && queriedPane.value.alphaMode != 2u)) {
            return SceneBuild::Material;
        }

        const ZHLN::Entity paneEnt = engine.Assets()->SpawnBox(
            {1.0f, 1.0f, 0.04f}, *paneMat
        ).ValueOr(ZHLN::Entity {});
        if (glass) {
            registry.Patch<ZHLN::Components::MeshComponent>(paneEnt, [](auto& mesh) { mesh.flags |= ZHLN::DrawFlags::ExcludeFromTLAS; });
        }
    }

    const bool camOk = engine.Entities()->PatchSingleton<ZHLN::Components::CameraComponent>([](auto& c) {
        auto& camera = c.camera;
        camera.position = {0.0f, 0.0f, 5.0f};
        camera.yaw      = ZHLN::DegF{-90.0f};
        camera.pitch    = ZHLN::DegF{0.0f};
        camera.fov      = ZHLN::DegF{60.0f};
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
        std::expected<void, ZHLN::ErrorCode> glass_composites_over_the_wall_opaque_occludes() {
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
        std::expected<void, ZHLN::ErrorCode> masked_transmission_and_texture_are_independent() {
            const auto engine = ZHLN::Test::Headless::AcquireEngine("Headless masked transmission");
            if (!engine.Valid()) return std::unexpected(TransparentMaterialError::EngineInitFailed);
            ZHLN::Test::Headless::DisableAA(*engine);
            auto& rc = *engine->Graphics();
            auto& reg = *engine->Entities();

            (void)engine->Graphics()->PatchSettings([](auto& gfx) {
                gfx.environment.fullBright       = 0;
                gfx.environment.ambientExposure  = 1.0f;
                gfx.post.mode                    = 0;
                gfx.post.enableSSR               = 0;
                gfx.rayTracing.enableReflections = false;
                gfx.post.vignetteIntensity       = 0.0f;
                gfx.post.glowIntensity           = 0.0f;
                gfx.post.bloomStrength           = 0.0f;
                gfx.post.tonemapper              = 3;
            });
            const bool camOk = engine->Entities()->PatchSingleton<ZHLN::Components::CameraComponent>([](auto& c) {
                auto& camera = c.camera;
                camera.position = {0.0f, 0.0f, 5.0f};
                camera.yaw = ZHLN::DegF{-90.0f};
                camera.pitch = ZHLN::DegF{0.0f};
                camera.fov = ZHLN::DegF{60.0f};
            });
            if (!ZHLN::Test::ExpectTrue(camOk)) {
                return std::unexpected(ZHLN::ErrorCode(ZHLN::Test::TestFrameworkError::AssertionFailed));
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
            const auto mask = rc.CreateTexture(std::as_bytes(std::span {maskPixels}), {side, side}, true);
            const auto transmission = rc.CreateTexture(std::as_bytes(std::span {transmissionPixels}), {side, side}, false);
            if (!mask || !transmission) {
                if (mask) rc.UnloadTexture(*mask);
                if (transmission) rc.UnloadTexture(*transmission);
                return std::unexpected(TransparentMaterialError::MaterialCreationFailed);
            }
            ZHLN::defer _([&] {
                engine->ClearScene();
                rc.UnloadTexture(*mask);
                rc.UnloadTexture(*transmission);
            });

            const auto wallMat = rc.CreateMaterial(ZHLN::COM::MaterialConfig {
                .baseColor = {1.0f, 1.0f, 1.0f, 1.0f}, .emissive = {2.0f, 2.0f, 2.0f}, .metallic = 0.0f, .roughness = 1.0f
            });
            const auto paneMat = rc.CreateMaterial(
                ZHLN::COM::MaterialConfig {
                    .baseColor   = {1.0f, 1.0f, 1.0f, 1.0f},
                    .metallic    = 0.0f,
                    .roughness   = 0.05f,
                    .alphaCutoff = 0.5f,
                    .albedoMap   = *mask,
                    .alphaMode   = 1
                },
                ZHLN::COM::MaterialTransmissionDesc {.transmissionMap = *transmission, .transmissionFactor = 1.0f}
            );
            if (!wallMat || !paneMat) {
                return std::unexpected(TransparentMaterialError::MaterialCreationFailed);
            }
            const auto paneView = rc.InspectMaterial(*paneMat);
            if (!paneView.has_value() ||
                (*paneView)->Config().alphaMode != 1u || (*paneView)->Transmission().transmissionMap != *transmission) {
                return std::unexpected(TransparentMaterialError::MaterialCreationFailed);
            }
            (void)engine->Assets()->SpawnBox(
                {4.0f, 3.0f, 0.04f},
                ZHLN::COM::SpawnPose {.position = {0.0, 0.0, -1.0}},
                *wallMat
            );
            const ZHLN::Entity pane = engine->Assets()->SpawnBox(
                {1.0f, 1.0f, 0.02f}, *paneMat
            ).ValueOr(ZHLN::Entity {});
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
    };
};

} // namespace
