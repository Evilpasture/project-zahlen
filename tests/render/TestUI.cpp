#include <UI/Host.hpp>
// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include <Zahlen/Math/Vec4.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include "TestsFramework.hpp"
#include <cmath>
#include "helpers/HeadlessEngineFixture.hpp"
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IWindowHost.hpp>
#include <Zahlen/COM/IActionContext.hpp>
#include <UI/GUI.hpp>
#include <Zahlen/Render/CapturedFrame.hpp>
#include <expected>
#include <string>
#include <vector>

enum class UITestError : uint8_t {
    EngineInitFailed             ZHLN_ANNOTATION(ZHLN::Description<"Failed to initialize headless Engine context for UI test."> {}) = 1,
    RenderOutputBlank            ZHLN_ANNOTATION(ZHLN::Description<"Rendered frame is blank or failed to capture."> {}),
    UINotRendered                ZHLN_ANNOTATION(ZHLN::Description<"Automated pixel analysis detected zero UI pixels on screen."> {}),
    ButtonClickInteractionFailed ZHLN_ANNOTATION(ZHLN::Description<"Button click interaction, state transitions, or callback dispatch failed."> {}),
    FrameDriveFailed             ZHLN_ANNOTATION(ZHLN::Description<"RenderContext::BeginFrame or EndFrame failed on the hand-driven UI frame."> {}),
    RenderTextureFailed          ZHLN_ANNOTATION(ZHLN::Description<"RenderContext::CreateRenderTexture failed for the second destination."> {}),
    SharedVertexRange            ZHLN_ANNOTATION(ZHLN::Description<"A UI call's vertices were replaced by another call in the same frame."> {}),
    SecondDestinationReplacedUI  ZHLN_ANNOTATION(ZHLN::Description<"A second destination in the frame replaced the window's own UI geometry."> {}),
    DestinationQueryFailed       ZHLN_ANNOTATION(ZHLN::Description<"RenderContext::GetAcquiredTarget did not answer what the frame had acquired."> {}),
};

namespace {

using ZHLN::Test::Image::MeasureSubRegion;
using ZHLN::Test::Image::RgbImage;

// The dominant-hue counters floor at an absolute 8-bit value, so a gate is a
// share of the sampled pixels rather than an absolute count.
[[nodiscard]] constexpr auto ShareAtLeast(uint32_t count, uint32_t pixels, double share = 0.05) noexcept -> bool {
    return pixels > 0 && static_cast<double>(count) >= share * static_cast<double>(pixels);
}

// One Clay frame's geometry, copied out of the context that built it.
//
// `GUI::Context::EndFrame` returns spans into storage the context owns until
// its next BeginFrame, and these tests hold two payloads at once: the copies
// are what make that legal.
struct SolidPayload {
    std::vector<ZHLN::UIBatch>          batches;
    std::vector<ZHLN::VertexPosition>   positions;
    std::vector<ZHLN::VertexSurface>    surfaces;

    [[nodiscard]] auto View() const noexcept -> ZHLN::UIDrawData {
        return ZHLN::UIDrawData {.batches = batches, .positions = positions, .surfaces = surfaces};
    }
};

// A single-colour box, plus same-colour text so the payload carries geometry
// even if a childless box were laid out to nothing -- the colour is what the
// capture is asked about, and the text never is a different hue than the box.
[[nodiscard]] auto BuildSolidBox(ZHLN::IEngine& engine, const ZHLN::FVec4& color, float size) -> SolidPayload {
    ZHLN::HostUI hostUI(engine);
    ZHLN::GUI::Context gui(hostUI.GetFontAtlas());
    ZHLN::GUI::Frame   ui = gui.BeginFrame(ZHLN::GUI::UIInput {.viewport = engine.WindowHost()->WindowExtent(engine.WindowHost()->PrimaryWindow()), .dt = 1.0f / 60.0f});
    ui.Box("Solid", ZHLN::GUI::BoxConfig {.width = {.fixed = size}, .height = {.fixed = size}, .color = color, .padding = 12.0f}, [&]() {
        ui.Text("X", 24.0f, color);
    });
    const ZHLN::UIDrawData frame = std::move(ui).End();

    SolidPayload payload;
    payload.batches.assign(frame.batches.begin(), frame.batches.end());
    payload.positions.assign(frame.positions.begin(), frame.positions.end());
    payload.surfaces.assign(frame.surfaces.begin(), frame.surfaces.end());
    return payload;
}

} // namespace

namespace {

struct UITestSuite {
    UITestSuite() {
        ZHLN::Test::Headless::BeginSession();
    }

    ~UITestSuite() {
        ZHLN::Test::Headless::EndSession();
    }

    static auto CreateTestEngine(uint32_t width = 640, uint32_t height = 480) -> ZHLN::Test::Headless::EngineView {
        return ZHLN::Test::Headless::AcquireEngine(ZHLN::Test::Headless::EngineOptions {.appName = "Headless UI Test", .width = width, .height = height});
    }

    struct Tests {
        std::expected<void, ZHLN::Test::TestFailure> immediate_mode_ui_rendering() {
            auto engine = CreateTestEngine(640, 480);
            if (!ZHLN::Test::ExpectTrue(engine.Valid())) {
                return std::unexpected(UITestError::EngineInitFailed);
            }

            auto& rc = *engine->Graphics();

            // Set up a simple UI scene
            ZHLN::HostUI hostUI(*engine);
            ZHLN::GUI::Context gui(hostUI.GetFontAtlas());
            auto composeUI = [&](float frameDt) {
                hostUI.BeginFrame();
                gui.SetFontAtlas(hostUI.GetFontAtlas());
                ZHLN::GUI::Frame ui = gui.BeginFrame(hostUI.ConsumeInput(frameDt));

                ui.Box(
                    "TestBox",
                    ZHLN::GUI::BoxConfig {
                        .width   = {.fixed = 200.0f},
                        .height  = {.fixed = 200.0f},
                        .color   = {0.0f, 1.0f, 0.0f, 1.0f}, // Pure Green Box
                        .padding = 20.0f
                    },
                    [&]() {
                        ui.Text("TEST", 20.0f, {0.0f, 0.0f, 1.0f, 1.0f}); // Pure Blue Text
                    }
                );

                hostUI.Submit(std::move(ui).End());
            };

            constexpr float dt = 1.0f / 60.0f;
            for (uint32_t frame = 0; frame < 5; ++frame) {
                engine->ProcessEvents();
                const auto status = (composeUI(dt), engine->Tick(dt));
                ZHLN::Test::ExpectTrue(status.HasValue());
            }

            // The frame comes back in memory; the .ppm is only a diagnostic
            // mirror, so the assertions below read the pixels the renderer
            // produced rather than a file this test just wrote.
            const std::string ppmPath = "headless_ui_output.ppm";
            const auto        frame   = ZHLN::Test::Headless::Capture(*engine, ppmPath);
            if (!frame.Valid()) {
                return std::unexpected(UITestError::RenderOutputBlank);
            }
            const std::vector<uint8_t>& pixels = frame.rgb;

            uint32_t greenBoxPixels = 0;
            uint32_t blueTextPixels = 0;

            for (size_t i = 0; i < pixels.size(); i += 3) {
                const uint8_t r = pixels[i + 0];
                const uint8_t g = pixels[i + 1];
                const uint8_t b = pixels[i + 2];

                if (g > 200 && r < 50 && b < 50) {
                    greenBoxPixels++;
                }
                // Blue text might have anti-aliasing/blending, check dominantly blue
                else if (b > 150 && r < 100 && g < 100) {
                    blueTextPixels++;
                }
            }

            ZHLN::Test::ExpectGt(greenBoxPixels, 1000u);
            ZHLN::Test::ExpectGt(blueTextPixels, 10u);

            if (greenBoxPixels < 1000u || blueTextPixels < 10u) {
                return std::unexpected(UITestError::UINotRendered);
            }

            ZHLN::Println("    [PASS] Immediate-mode UI rendered {} green box pixels and {} blue text pixels.", greenBoxPixels, blueTextPixels);
            return {};
        }

        std::expected<void, ZHLN::Test::TestFailure> button_click_interaction_and_states() {
            auto engine = CreateTestEngine(640, 480);
            if (!ZHLN::Test::ExpectTrue(engine.Valid())) {
                return std::unexpected(UITestError::EngineInitFailed);
            }

            // Drive the GUI the way a host that owns its pointer does: hand the
            // frame's UI input in, then run the frame. This is the real seam
            // (HostUI::SubmitInput), not a fabricated one: ConsumeInput
            // returns exactly this vector for the frame it was submitted for, and
            // the device path is not touched. A host with a compositor or a
            // remote pointer uses the same call.
            ZHLN::HostUI hostUI(*engine);
            auto setInput = [&](float mx, float my, bool lbutton) {
                ZHLN::GUI::UIInput ui {};
                ui.mouseX       = mx;
                ui.mouseY       = my;
                ui.mouseDown[0] = lbutton;
                hostUI.SubmitInput(ui);
            };

            uint32_t clickCountA = 0;
            uint32_t clickCountB = 0;
            uint32_t hoverCountA = 0;
            bool     isHoveredA  = false;
            bool     isHoveredB  = false;
            bool     isActiveA   = false;
            bool     isActiveB   = false;
            bool     wasClickedA = false;
            bool     wasClickedB = false;

            ZHLN::GUI::Context gui(hostUI.GetFontAtlas());
            auto composeUI = [&](float frameDt) {
                hostUI.BeginFrame();
                gui.SetFontAtlas(hostUI.GetFontAtlas());
                ZHLN::GUI::Frame ui = gui.BeginFrame(hostUI.ConsumeInput(frameDt));

                ui.Box(
                    "Container",
                    ZHLN::GUI::BoxConfig {
                        .width     = {.fixed = 300.0f},
                        .height    = {.fixed = 200.0f},
                        .padding   = 20.0f,
                        .gap       = 10.0f,
                        .direction = ZHLN::GUI::Direction::Column
                    },
                    [&]() {
                        wasClickedA = ui.Button("ButtonA", [&]() { clickCountA++; }, [&]() { hoverCountA++; });
                        isHoveredA  = ui.IsItemHovered();
                        isActiveA   = ui.IsItemActive();

                        wasClickedB = ui.Button("ButtonB", [&]() { clickCountB++; });
                        isHoveredB  = ui.IsItemHovered();
                        isActiveB   = ui.IsItemActive();
                    }
                );

                hostUI.Submit(std::move(ui).End());
            };

            constexpr float dt = 1.0f / 60.0f;

            // Frame 1: Initial layout establishment (mouse at 0, 0, unpressed)
            setInput(0.0f, 0.0f, false);
            engine->ProcessEvents();
            (void) (composeUI(dt), engine->Tick(dt));
            ZHLN::Test::ExpectFalse(wasClickedA);
            ZHLN::Test::ExpectFalse(wasClickedB);
            ZHLN::Test::ExpectEq(clickCountA, 0u);
            ZHLN::Test::ExpectEq(clickCountB, 0u);

            // Frame 2: Mouse hovers over ButtonA (approx x: 50, y: 35), unpressed
            setInput(50.0f, 35.0f, false);
            engine->ProcessEvents();
            (void) (composeUI(dt), engine->Tick(dt));
            ZHLN::Test::ExpectFalse(wasClickedA);
            ZHLN::Test::ExpectTrue(isHoveredA);
            ZHLN::Test::ExpectFalse(isActiveA);
            ZHLN::Test::ExpectFalse(wasClickedB);
            ZHLN::Test::ExpectFalse(isHoveredB);
            ZHLN::Test::ExpectFalse(isActiveB);
            ZHLN::Test::ExpectEq(clickCountA, 0u);
            ZHLN::Test::ExpectGt(hoverCountA, 0u);

            // Frame 3: Mouse pressed down this frame over ButtonA
            setInput(50.0f, 35.0f, true);
            engine->ProcessEvents();
            (void) (composeUI(dt), engine->Tick(dt));
            ZHLN::Test::ExpectTrue(wasClickedA);
            ZHLN::Test::ExpectTrue(isHoveredA);
            ZHLN::Test::ExpectTrue(isActiveA);
            ZHLN::Test::ExpectFalse(wasClickedB);
            ZHLN::Test::ExpectEq(clickCountA, 1u);
            ZHLN::Test::ExpectEq(clickCountB, 0u);

            // Frame 4: Button is held down across next frame (single-fire guarantee: should NOT click again)
            setInput(50.0f, 35.0f, true);
            engine->ProcessEvents();
            (void) (composeUI(dt), engine->Tick(dt));
            ZHLN::Test::ExpectFalse(wasClickedA);
            ZHLN::Test::ExpectTrue(isHoveredA);
            ZHLN::Test::ExpectTrue(isActiveA);
            ZHLN::Test::ExpectFalse(wasClickedB);
            ZHLN::Test::ExpectEq(clickCountA, 1u);

            // Frame 5: Mouse released over ButtonA
            setInput(50.0f, 35.0f, false);
            engine->ProcessEvents();
            (void) (composeUI(dt), engine->Tick(dt));
            ZHLN::Test::ExpectFalse(wasClickedA);
            ZHLN::Test::ExpectTrue(isHoveredA);
            ZHLN::Test::ExpectFalse(isActiveA);
            ZHLN::Test::ExpectEq(clickCountA, 1u);

            // Frame 6: Mouse pressed outside (at 500, 400) and dragged onto ButtonB (at 50, 85)
            // Drag-into-click prevention test
            setInput(500.0f, 400.0f, true);
            engine->ProcessEvents();
            (void) (composeUI(dt), engine->Tick(dt));
            // Move mouse over ButtonB while still held down from previous frame
            setInput(50.0f, 85.0f, true);
            engine->ProcessEvents();
            (void) (composeUI(dt), engine->Tick(dt));
            ZHLN::Test::ExpectFalse(wasClickedB); // Drag-into-hover must NOT trigger click
            ZHLN::Test::ExpectEq(clickCountB, 0u);

            // Frame 7: Release mouse over ButtonB, then press again to verify ButtonB clicks cleanly
            setInput(50.0f, 85.0f, false);
            engine->ProcessEvents();
            (void) (composeUI(dt), engine->Tick(dt));
            setInput(50.0f, 85.0f, true);
            engine->ProcessEvents();
            (void) (composeUI(dt), engine->Tick(dt));
            ZHLN::Test::ExpectTrue(wasClickedB);
            ZHLN::Test::ExpectEq(clickCountA, 1u);
            ZHLN::Test::ExpectEq(clickCountB, 1u);

            return {};
        }

        // Two RenderUI calls in one frame share the frame's vertex slot. The
        // slot is double-buffered by frame, not by call, and Record used to
        // memcpy every payload to offset 0 and address its batches from there:
        // the second call -- in the editor, the preview window's chrome --
        // replaced the first call's vertices before either command buffer
        // executed, so the window the user was looking at drew the preview's
        // geometry.
        //
        // The invariant belongs to the call, not to the destination: a call
        // owns the vertices it wrote until the frame ends. Two calls into two
        // bands of one window make both halves readable in a single capture,
        // which is what a headless engine can observe (it has no second
        // swapchain to capture).

        // A headless engine lends its window host and answers without a window:
        // the primary extent is the offscreen extent, host input is zeroed, the
        // cursor mode is System, and the device reports OffscreenOnly, which the
        // UI editor checks. QueryInterface reaches the same subobject.
        std::expected<void, ZHLN::Test::TestFailure> headless_engine_lends_an_offscreen_window_host() {
            auto engine = CreateTestEngine(640, 480);
            if (!ZHLN::Test::ExpectTrue(engine.Valid())) {
                return std::unexpected(UITestError::EngineInitFailed);
            }
            ZHLN::Test::ExpectTrue(engine->WindowHost() != nullptr);
            ZHLN::Test::ExpectTrue(engine->QueryInterface(ZHLN::COM::InterfaceIdOf<ZHLN::IWindowHost>()) != nullptr);
            ZHLN::Test::ExpectTrue(engine->Graphics() != nullptr);
            ZHLN::Test::ExpectTrue(engine->Graphics()->GetDeviceInfo().presentationMode == ZHLN::PresentationMode::OffscreenOnly);
            const ZHLN::Extent2D extent = engine->WindowHost()->WindowExtent(engine->WindowHost()->PrimaryWindow());
            ZHLN::Test::ExpectEq(extent.width, uint32_t {640});
            ZHLN::Test::ExpectEq(extent.height, uint32_t {480});
            const ZHLN::HostInputInfo hostInput = engine->WindowHost()->ReadHostInput(engine->WindowHost()->PrimaryWindow(), true);
            ZHLN::Test::ExpectTrue(hostInput.pressedKeyCount == 0 && hostInput.characterCount == 0 && hostInput.mouseX == 0.0f && hostInput.mouseY == 0.0f);
            ZHLN::Test::ExpectTrue(engine->WindowHost()->GetCursorMode(engine->WindowHost()->PrimaryWindow()) == ZHLN::CursorMode::System);

            ZHLN::HostUI hostUI(*engine);
            hostUI.SubmitInput(ZHLN::GUI::UIInput {.viewport = engine->WindowHost()->WindowExtent(engine->WindowHost()->PrimaryWindow()), .dt = 1.0f / 60.0f});
            const auto input = hostUI.ConsumeInput(1.0f / 60.0f, ZHLN::WindowID::Primary);
            ZHLN::Test::ExpectEq(input.viewport.width, uint32_t {640});
            ZHLN::Test::ExpectEq(input.viewport.height, uint32_t {480});
            hostUI.BeginFrame();
            hostUI.Submit({});
            ZHLN::Test::ExpectTrue(engine->Tick(1.0f / 60.0f).HasValue());
            return {};
        }

        // The custom cursor is drawn only while a window shows CursorMode::Custom,
        // and a headless engine has no window to show one in, so what is checked
        // is the geometry, a pure function of the position and style: one batch
        // of two discs, each a fan of kSegments triangles around the cursor
        // position, outline first and at the larger radius, each vertex carrying
        // its disc's colour.
        std::expected<void, ZHLN::Test::TestFailure> custom_cursor_geometry() {
            const ZHLN::CustomCursorStyle style {
                .innerRadius   = 3.5f,
                .outlineRadius = 5.5f,
                .innerColor    = {.data = 0xFAFFFFFFu},
                .outlineColor  = {.data = 0xE6140E0Eu},
            };
            const ZHLN::CustomCursor cursor(100.0f, 80.0f, style);
            const auto               draw = cursor.DrawData();
            ZHLN::Test::ExpectEq(draw.batches.size(), size_t {1});
            ZHLN::Test::ExpectEq(draw.positions.size(), ZHLN::CustomCursor::kVertexCount);
            ZHLN::Test::ExpectEq(draw.surfaces.size(), ZHLN::CustomCursor::kVertexCount);
            if (!ZHLN::Test::ExpectTrue(!draw.batches.empty())) {
                return std::unexpected(UITestError::UINotRendered);
            }
            ZHLN::Test::ExpectEq(draw.batches[0].vertexStart, uint32_t {0});
            ZHLN::Test::ExpectEq(draw.batches[0].vertexCount, uint32_t {ZHLN::CustomCursor::kVertexCount});
            const auto radiusFrom = [&](size_t vertex) {
                const auto& position = draw.positions[vertex].position;
                return std::hypot(position[0] - 100.0f, position[1] - 80.0f);
            };
            constexpr size_t half = ZHLN::CustomCursor::kVertexCount / 2;
            for (size_t i = 0; i < ZHLN::CustomCursor::kSegments; ++i) {
                const size_t outline = i * 3;
                const size_t inner   = half + i * 3;
                ZHLN::Test::ExpectTrue(radiusFrom(outline) < 0.001f);
                ZHLN::Test::ExpectTrue(std::abs(radiusFrom(outline + 1) - style.outlineRadius) < 0.001f);
                ZHLN::Test::ExpectTrue(std::abs(radiusFrom(outline + 2) - style.outlineRadius) < 0.001f);
                ZHLN::Test::ExpectEq(draw.surfaces[outline].color.data, style.outlineColor.data);
                ZHLN::Test::ExpectTrue(radiusFrom(inner) < 0.001f);
                ZHLN::Test::ExpectTrue(std::abs(radiusFrom(inner + 1) - style.innerRadius) < 0.001f);
                ZHLN::Test::ExpectTrue(std::abs(radiusFrom(inner + 2) - style.innerRadius) < 0.001f);
                ZHLN::Test::ExpectEq(draw.surfaces[inner].color.data, style.innerColor.data);
            }
            return {};
        }
    };
};

} // namespace
