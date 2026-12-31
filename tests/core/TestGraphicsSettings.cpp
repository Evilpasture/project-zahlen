// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

// Pure-logic coverage of the quality policy in <App/QualityPresets.hpp>
// -- sparse presets, tier detection -- of the compile-time validated
// ZHLN::Render::* field wrappers in <Zahlen/COM/GraphicsTypes.hpp>, and of the
// configuration-equality semantics GraphicsSettings keeps for renderer delta
// detection. No GPU / engine required.
//
// What this file does not do is assert tuned constant values. A preset exists
// to be retuned, and a test that restates the table only reports that someone
// edited two files. What is asserted is the shape a retune has to keep: tiers
// are ordered by cost, detection reads the signature and nothing else, presets
// are sparse and never write blit colour style keys, and ConfigEquals compares
// the AA settings rather than any per-frame state.

#include "TestsFramework.hpp"
#include <Zahlen/Math/Vec3.hpp>
#include <App/QualityPresets.hpp>
#include <Zahlen/COM/GraphicsTypes.hpp>
#include <Zahlen/Render/GraphicsSettings.hpp>
#include <array>
#include <cstdint>
#include <span>
#include <string_view>

using namespace ZHLN;

namespace {

constexpr std::array kCostLadder {QualityLevel::Low, QualityLevel::Medium, QualityLevel::High, QualityLevel::Ultra};

struct TierBudget {
    std::string_view label;
    uint64_t         value;
};

void ApplyTier(GraphicsSettings& settings, QualityLevel tier) {
    const std::span<const SettingEntry> patch = QualityTier {tier};
    if (!patch.empty()) {
        (void)UnpackSliceSettings(settings, patch);
    }
}

[[nodiscard]] auto Budgets(const GraphicsSettings& settings) -> std::array<TierBudget, 10> {
    return {{
        {"shadow map resolution", settings.shadows.resolution},
        {"gi samples", static_cast<uint64_t>(settings.post.giSamples)},
        {"screen-space reflections", static_cast<uint64_t>(settings.post.enableSSR)},
        {"ray-traced reflections", static_cast<uint64_t>(settings.rayTracing.enableReflections)},
        {"ray-traced shadows", static_cast<uint64_t>(settings.rayTracing.enableShadows)},
        {"ray-traced diffuse GI", static_cast<uint64_t>(settings.rayTracing.enableDiffuseGI)},
        {"rt shadow samples", settings.rayTracing.shadowSamples},
        {"rt reflection samples", settings.rayTracing.reflectionSamples},
        {"rt denoiser passes", settings.rayTracing.denoiserPasses},
        {"rt max bounces", settings.rayTracing.maxBounces},
    }};
}

struct BlitStyle {
    float       exposure;
    float       bloomStrength;
    float       contrast;
    float       saturation;
    int         tonemapper;
    ZHLN::FVec3 colorFilter;

    auto operator==(const BlitStyle&) const noexcept -> bool = default;
};

[[nodiscard]] auto StyleOf(const GraphicsSettings& settings) -> BlitStyle {
    return {settings.post.exposure,   settings.post.bloomStrength, settings.post.contrast,
            settings.post.saturation, settings.post.tonemapper,    settings.post.colorFilter};
}

[[nodiscard]] auto AADifferingFrom(AAMode current) -> AAMode {
    for (const AAMode candidate : {AAMode::None, AAMode::FXAA, AAMode::SMAA}) {
        if (candidate != current) {
            return candidate;
        }
    }
    return current;
}

[[nodiscard]] auto PackedOf(const GraphicsSettings& settings) -> std::array<SettingEntry, SliceSettingsLeafCount<GraphicsSettings>()> {
    return PackSliceSettings(settings);
}

struct GraphicsSettingsSuite {
    GraphicsSettingsSuite() = default;

    enum class GraphicsSettingsTestError : uint8_t {
        PresetDetectionFailed ZHLN_ANNOTATION(ZHLN::Description<"DetectPreset() did not report the tier the settings were configured for."> {}) = 1,
        TierBudgetRegression  ZHLN_ANNOTATION(ZHLN::Description<"A higher tier allocated less of a resource than a lower tier, or the top tier allocated no more than the bottom."> {}),
        PresetSignatureDrift  ZHLN_ANNOTATION(ZHLN::Description<"Applying Custom, or applying a tier twice, moved a signature field."> {}),
        ConfigEqualityFailed  ZHLN_ANNOTATION(ZHLN::Description<"Two GraphicsSettings values that should be identical compared unequal."> {}),
        TierLabelFailed       ZHLN_ANNOTATION(ZHLN::Description<"Reflection did not name a QualityLevel tier."> {}),
        StyleControlsFailed   ZHLN_ANNOTATION(ZHLN::Description<"Blit colour-style controls were not retained as non-signature graphics settings."> {}),
        FieldPatchFailed      ZHLN_ANNOTATION(ZHLN::Description<"ZHLN::Render::* field patch round-trip did not match the expected setting values."> {}),
    };

    struct Tests {
        // --- 1. Defaults are a configuration, not a tier ---------------------
        std::expected<void, ZHLN::Test::TestFailure> defaults_are_not_a_named_tier() {
            const GraphicsSettings defaults {};
            if (!ZHLN::Test::ExpectEq(DetectPreset(PackedOf(defaults)), QualityLevel::Custom)) {
                return std::unexpected(GraphicsSettingsTestError::PresetDetectionFailed);
            }
            if (!ZHLN::Test::ExpectEq(defaults.qualityPreset, QualityLevel::Custom)) {
                return std::unexpected(GraphicsSettingsTestError::PresetDetectionFailed);
            }
            if (!ZHLN::Test::ExpectTrue(defaults.ConfigEquals(GraphicsSettings {}))) {
                return std::unexpected(GraphicsSettingsTestError::ConfigEqualityFailed);
            }
            return {};
        }

        // --- 2. Higher tiers allocate at least as much as lower tiers ---------
        std::expected<void, ZHLN::Test::TestFailure> tier_cost_is_ordered() {
            std::array<GraphicsSettings, kCostLadder.size()> rung {};
            for (size_t i = 0; i < kCostLadder.size(); ++i) {
                ApplyTier(rung[i], kCostLadder[i]);
            }

            for (size_t i = 1; i < rung.size(); ++i) {
                const auto below = Budgets(rung[i - 1]);
                const auto above = Budgets(rung[i]);
                for (size_t b = 0; b < below.size(); ++b) {
                    if (ZHLN::Test::ExpectGe(above[b].value, below[b].value)) {
                        continue;
                    }
                    ZHLN::Println("    [FAIL] {} to {}: {}", std::format("{}", kCostLadder[i - 1]), std::format("{}", kCostLadder[i]), above[b].label);
                    return std::unexpected(GraphicsSettingsTestError::TierBudgetRegression);
                }
            }

            const auto cheapest = Budgets(rung.front());
            const auto dearest  = Budgets(rung.back());
            for (size_t b = 0; b < cheapest.size(); ++b) {
                if (ZHLN::Test::ExpectGt(dearest[b].value, cheapest[b].value)) {
                    continue;
                }
                ZHLN::Println("    [FAIL] {} does not buy more {} than {}", std::format("{}", kCostLadder.back()), dearest[b].label, std::format("{}", kCostLadder.front()));
                return std::unexpected(GraphicsSettingsTestError::TierBudgetRegression);
            }

            for (const GraphicsSettings& settings : rung) {
                if (!ZHLN::Test::ExpectNe(settings.antiAliasing.mode, AAMode::None)) {
                    return std::unexpected(GraphicsSettingsTestError::TierBudgetRegression);
                }
            }
            return {};
        }

        // --- 3. Round-trip: ApplyTier -> DetectPreset ------------------------
        std::expected<void, ZHLN::Test::TestFailure> preset_round_trip_detection() {
            for (const QualityLevel tier : kCostLadder) {
                GraphicsSettings gfx {};
                ApplyTier(gfx, tier);
                if (!ZHLN::Test::ExpectEq(DetectPreset(PackedOf(gfx)), tier)) {
                    return std::unexpected(GraphicsSettingsTestError::PresetDetectionFailed);
                }
                if (!ZHLN::Test::ExpectEq(DetectPreset(QualityTier {tier}), tier)) {
                    return std::unexpected(GraphicsSettingsTestError::PresetDetectionFailed);
                }
                if (!ZHLN::Test::ExpectEq(gfx.qualityPreset, tier)) {
                    return std::unexpected(GraphicsSettingsTestError::PresetDetectionFailed);
                }

                const auto firstSignature = SignatureOf(PackedOf(gfx));
                ApplyTier(gfx, tier);
                if (!ZHLN::Test::ExpectTrue(SignatureOf(PackedOf(gfx)) == firstSignature)) {
                    return std::unexpected(GraphicsSettingsTestError::PresetSignatureDrift);
                }
            }
            return {};
        }

        // --- 4. Detection reads the signature, and only the signature --------
        std::expected<void, ZHLN::Test::TestFailure> tier_detection_reads_only_the_signature() {
            GraphicsSettings gfx {};
            ApplyTier(gfx, QualityLevel::High);
            const GraphicsSettings tuned = gfx;

            gfx.shadows.sunSize *= 2.0f;
            gfx.post.vignetteIntensity += 1.0f;
            gfx.post.glowIntensity += 1.0f;
            gfx.post.exposure *= 2.0f;
            gfx.environment.ambientExposure *= 2.0f;
            gfx.antiAliasing.fxaaSubpix *= 0.5f;
            gfx.antiAliasing.fxaaEdgeThreshold *= 0.5f;
            gfx.rayTracing.roughnessCutoff *= 0.5f;
            gfx.rayTracing.alphaTestingInBVH = !gfx.rayTracing.alphaTestingInBVH;
            if (!ZHLN::Test::ExpectEq(DetectPreset(PackedOf(gfx)), QualityLevel::High)) {
                return std::unexpected(GraphicsSettingsTestError::PresetDetectionFailed);
            }

            gfx.post.giSamples += 1;
            if (!ZHLN::Test::ExpectEq(DetectPreset(PackedOf(gfx)), QualityLevel::Custom)) {
                return std::unexpected(GraphicsSettingsTestError::PresetDetectionFailed);
            }

            gfx = tuned;
            if (!ZHLN::Test::ExpectEq(DetectPreset(PackedOf(gfx)), QualityLevel::High)) {
                return std::unexpected(GraphicsSettingsTestError::PresetDetectionFailed);
            }
            return {};
        }

        // --- 5. Blit colour style is never emitted by a preset ---------------
        std::expected<void, ZHLN::Test::TestFailure> blit_style_is_non_signature_configuration() {
            GraphicsSettings baseline {};
            GraphicsSettings styled {};
            ApplyTier(styled, QualityLevel::High);

            styled.post.exposure      = 0.02f;
            styled.post.bloomStrength = 0.8f;
            styled.post.contrast      = 1.1f;
            styled.post.saturation    = 0.85f;
            styled.post.tonemapper    = 1;
            styled.post.colorFilter   = {1.0f, 0.9f, 0.8f};
            const BlitStyle style = StyleOf(styled);

            for (const QualityLevel tier : kCostLadder) {
                ApplyTier(styled, tier);
                if (!ZHLN::Test::ExpectTrue(StyleOf(styled) == style)) {
                    ZHLN::Println("    [FAIL] {} overwrote blit colour style", std::format("{}", tier));
                    return std::unexpected(GraphicsSettingsTestError::StyleControlsFailed);
                }
                for (const SettingEntry& entry : static_cast<std::span<const SettingEntry>>(QualityTier {tier})) {
                    const uint64_t h = entry.KeyHash();
                    if (h == Hash64(Render::Post::Exposure::kKeyView) ||
                        h == Hash64(Render::Post::BloomStrength::kKeyView) ||
                        h == Hash64(Render::Post::Contrast::kKeyView) ||
                        h == Hash64(Render::Post::Saturation::kKeyView) ||
                        h == Hash64(Render::Post::Tonemapper::kKeyView) ||
                        h == Hash64(Render::Post::ColorFilter::kKeyView)) {
                        return std::unexpected(GraphicsSettingsTestError::StyleControlsFailed);
                    }
                }
            }
            if (!ZHLN::Test::ExpectEq(DetectPreset(PackedOf(styled)), QualityLevel::Ultra)) {
                return std::unexpected(GraphicsSettingsTestError::StyleControlsFailed);
            }

            styled               = baseline;
            styled.post.exposure = 0.02f;
            if (!ZHLN::Test::ExpectFalse(baseline.ConfigEquals(styled))) {
                return std::unexpected(GraphicsSettingsTestError::StyleControlsFailed);
            }
            return {};
        }

        // --- 6. Custom is the absence of a preset, not a tier ----------------
        std::expected<void, ZHLN::Test::TestFailure> custom_preset_is_noop() {
            GraphicsSettings gfx {};
            ApplyTier(gfx, QualityLevel::Ultra);
            const GraphicsSettings before = gfx;

            if (!ZHLN::Test::ExpectTrue(static_cast<std::span<const SettingEntry>>(QualityTier {QualityLevel::Custom}).empty())) {
                return std::unexpected(GraphicsSettingsTestError::PresetSignatureDrift);
            }
            ApplyTier(gfx, QualityLevel::Custom);
            if (!ZHLN::Test::ExpectTrue(SignatureOf(PackedOf(gfx)) == SignatureOf(PackedOf(before)))) {
                return std::unexpected(GraphicsSettingsTestError::PresetSignatureDrift);
            }
            if (!ZHLN::Test::ExpectEq(DetectPreset(PackedOf(gfx)), QualityLevel::Ultra)) {
                return std::unexpected(GraphicsSettingsTestError::PresetDetectionFailed);
            }
            if (!ZHLN::Test::ExpectEq(gfx.qualityPreset, QualityLevel::Ultra)) {
                return std::unexpected(GraphicsSettingsTestError::PresetDetectionFailed);
            }
            return {};
        }

        // --- 7. ConfigEquals catches configuration changes -------------------
        std::expected<void, ZHLN::Test::TestFailure> config_equality_semantics() {
            GraphicsSettings a {};
            GraphicsSettings b {};

            if (!ZHLN::Test::ExpectTrue(a.ConfigEquals(b))) {
                return std::unexpected(GraphicsSettingsTestError::ConfigEqualityFailed);
            }

            b.shadows.resolution = a.shadows.resolution + 1;
            if (!ZHLN::Test::ExpectFalse(a.ConfigEquals(b))) {
                return std::unexpected(GraphicsSettingsTestError::ConfigEqualityFailed);
            }

            b                   = a;
            b.antiAliasing.mode = AADifferingFrom(a.antiAliasing.mode);
            if (!ZHLN::Test::ExpectFalse(a.ConfigEquals(b))) {
                return std::unexpected(GraphicsSettingsTestError::ConfigEqualityFailed);
            }
            b.antiAliasing.mode = a.antiAliasing.mode;
            if (!ZHLN::Test::ExpectTrue(a.ConfigEquals(b))) {
                return std::unexpected(GraphicsSettingsTestError::ConfigEqualityFailed);
            }
            return {};
        }

        // --- 8. Tier labels come from the reflection machinery ---------------
        std::expected<void, ZHLN::Test::TestFailure> quality_level_labels() {
            if (!(ZHLN::Test::ExpectEq(std::format("{}", QualityLevel::Low), "Low") &&
                  ZHLN::Test::ExpectEq(std::format("{}", QualityLevel::Medium), "Medium"))) {
                return std::unexpected(GraphicsSettingsTestError::TierLabelFailed);
            }
            if (!(ZHLN::Test::ExpectEq(std::format("{}", QualityLevel::High), "High") &&
                  ZHLN::Test::ExpectEq(std::format("{}", QualityLevel::Ultra), "Ultra") &&
                  ZHLN::Test::ExpectEq(std::format("{}", QualityLevel::Custom), "Custom"))) {
                return std::unexpected(GraphicsSettingsTestError::TierLabelFailed);
            }
            return {};
        }

        // --- 9. Sparse Render::SettingGroup applies without touching siblings
        std::expected<void, ZHLN::Test::TestFailure> sparse_field_patch_round_trip() {
            GraphicsSettings gfx {};
            gfx.post.bloomStrength = 0.75f;
            using CustomPatch = Render::SettingGroup<
                Render::Post::Exposure {0.25f},
                Render::AA::Mode {AAMode::FXAA},
                Render::Shadows::Resolution {1024u},
                Render::RT::Reflections {true},
                Render::Env::SkyZenith {{0.1f, 0.2f, 0.3f, 1.0f}}
            >;
            constexpr CustomPatch patch {};
            if (!ZHLN::Test::ExpectTrue(UnpackSliceSettings(gfx, patch))) {
                return std::unexpected(GraphicsSettingsTestError::FieldPatchFailed);
            }
            if (!(ZHLN::Test::ExpectEq(gfx.post.exposure, 0.25f) &&
                  ZHLN::Test::ExpectEq(gfx.post.bloomStrength, 0.75f) &&
                  ZHLN::Test::ExpectEq(gfx.antiAliasing.mode, AAMode::FXAA) &&
                  ZHLN::Test::ExpectEq(gfx.shadows.resolution, 1024u) &&
                  ZHLN::Test::ExpectTrue(gfx.rayTracing.enableReflections))) {
                return std::unexpected(GraphicsSettingsTestError::FieldPatchFailed);
            }
            const auto unpackedAA = Render::UnpackValue<AAMode>(CustomPatch::kEntries[1]);
            if (!ZHLN::Test::ExpectTrue(unpackedAA.has_value() && *unpackedAA == AAMode::FXAA)) {
                return std::unexpected(GraphicsSettingsTestError::FieldPatchFailed);
            }
            return {};
        }
    };
};

} // namespace
