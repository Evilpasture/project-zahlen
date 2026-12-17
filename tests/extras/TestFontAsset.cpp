// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

// tests/core/TestFontAsset.cpp
//
// The baked-font seam, without a GPU and without an outline font: the cooked
// 'FNT0' decoder, the data-driven FontAtlas metrics, and the embedded default
// bake every zero-asset build boots with. Core never parses TTF -- what is
// asserted here is that it consumes pre-baked atlases, and what it does with
// bytes that do not describe one.

#include "TestsFramework.hpp"
#include <FontCodec/FontCodec.hpp>
#include <UI/Font.hpp>
#include <UI/FontLoader.hpp>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <optional>
#include <type_traits>
#include <vector>

static_assert(!std::is_default_constructible_v<ZHLN::FontAtlas>, "FontAtlas has no empty sentinel state; use std::optional<FontAtlas>.");
static_assert(std::is_copy_constructible_v<ZHLN::FontAtlas>);
static_assert(std::is_copy_assignable_v<ZHLN::FontAtlas>);
static_assert(std::is_move_constructible_v<ZHLN::FontAtlas>);
static_assert(std::is_move_assignable_v<ZHLN::FontAtlas>);

enum class FontAssetTestError : uint8_t {
    DecodeFailed ZHLN_ANNOTATION(ZHLN::Description<"cooked font blob did not decode"> {}) = 1,
    EncodeFailed ZHLN_ANNOTATION(ZHLN::Description<"test fixture could not build a cooked font blob"> {}) = 2,
    BakeMissing  ZHLN_ANNOTATION(ZHLN::Description<"embedded default bake is missing or empty"> {}) = 3,
};

namespace {

/// Two glyphs over a 4x4 coverage atlas: the smallest asset that exercises the
/// whole container (header, glyph table, pixels) through the public codec.
auto MakeSampleAsset() -> ZHLN::GUI::BakedFontAsset {
    ZHLN::GUI::BakedFontAsset asset;
    asset.atlasWidth     = 4;
    asset.atlasHeight    = 4;
    asset.firstCodepoint = 65;
    asset.fontSize       = 32.0f;
    asset.baseline       = 28.0f;
    asset.lineHeight     = 36.0f;
    asset.isSDF          = true;
    asset.glyphs         = {
        {.x0 = 0.0f, .y0 = 0.0f, .x1 = 2.0f, .y1 = 2.0f, .xoff = -1.0f, .yoff = -2.0f, .xadvance = 10.5f},
        {.x0 = 2.0f, .y0 = 0.0f, .x1 = 4.0f, .y1 = 4.0f, .xoff = 0.0f, .yoff = 0.0f, .xadvance = 12.0f},
    };
    asset.coverage.resize(16);
    for (uint8_t i = 0; i < 16; ++i) {
        asset.coverage[i] = i;
    }
    return asset;
}

void PatchU32LE(std::vector<std::byte>& blob, size_t offset, uint32_t value) {
    for (size_t i = 0; i < 4; ++i) {
        blob[offset + i] = static_cast<std::byte>((value >> (i * 8u)) & 0xFFu);
    }
}

auto SyntheticLoader(void* user) -> std::optional<ZHLN::GUI::BakedFontAsset> {
    if (user == nullptr || !*static_cast<const bool*>(user)) {
        return std::nullopt;
    }
    ZHLN::GUI::BakedFontAsset out;
    out.atlasWidth  = 8;
    out.atlasHeight = 8;
    out.coverage.assign(64, 0xFF);
    out.glyphs.resize(1);
    out.glyphs[0].xadvance = 7.0f;
    return out;
}

} // namespace

namespace {

struct FontAssetTestSuite {
    struct Tests {
        std::expected<void, ZHLN::Test::TestFailure> cooked_font_round_trip() {
            const auto encoded = ZHLN::GUI::EncodeCookedFont(MakeSampleAsset());
            if (!ZHLN::Test::ExpectTrue(encoded.has_value())) {
                return std::unexpected(FontAssetTestError::EncodeFailed);
            }
            auto font = ZHLN::GUI::DecodeCookedFont(*encoded);
            if (!ZHLN::Test::ExpectTrue(font.has_value())) {
                return std::unexpected(FontAssetTestError::DecodeFailed);
            }

            ZHLN::Test::ExpectEq(font->atlasWidth, 4u);
            ZHLN::Test::ExpectEq(font->atlasHeight, 4u);
            ZHLN::Test::ExpectEq(font->firstCodepoint, 65u);
            ZHLN::Test::ExpectEq(font->fontSize, 32.0f);
            ZHLN::Test::ExpectEq(font->baseline, 28.0f);
            ZHLN::Test::ExpectEq(font->lineHeight, 36.0f);
            ZHLN::Test::ExpectTrue(font->isSDF);
            ZHLN::Test::ExpectEq(font->glyphs.size(), 2u);
            ZHLN::Test::ExpectEq(font->glyphs[0].xadvance, 10.5f);
            ZHLN::Test::ExpectEq(font->glyphs[0].yoff, -2.0f);
            ZHLN::Test::ExpectEq(font->glyphs[1].y1, 4.0f);
            ZHLN::Test::ExpectEq(font->coverage.size(), 16u);
            ZHLN::Test::ExpectEq(font->coverage[5], uint8_t {5});

            return {};
        }

        std::expected<void, ZHLN::Test::TestFailure> cooked_font_rejects_garbage() {
            const auto encoded = ZHLN::GUI::EncodeCookedFont(MakeSampleAsset());
            if (!ZHLN::Test::ExpectTrue(encoded.has_value())) {
                return std::unexpected(FontAssetTestError::EncodeFailed);
            }

            // Wrong magic (bytes 0..3).
            auto badMagic = *encoded;
            PatchU32LE(badMagic, 0, 0xDEADBEEFu);
            const auto magicRes = ZHLN::GUI::DecodeCookedFont(badMagic);
            ZHLN::Test::ExpectFalse(magicRes.has_value());
            if (!magicRes) {
                ZHLN::Test::ExpectEq(magicRes.error(), ZHLN::GUI::FontAssetError::BadMagic);
            }

            // Unknown version (bytes 4..7).
            auto badVersion = *encoded;
            PatchU32LE(badVersion, 4, 99u);
            const auto verRes = ZHLN::GUI::DecodeCookedFont(badVersion);
            ZHLN::Test::ExpectFalse(verRes.has_value());
            if (!verRes) {
                ZHLN::Test::ExpectEq(verRes.error(), ZHLN::GUI::FontAssetError::UnsupportedVersion);
            }

            // Coverage size that disagrees with the atlas dimensions (bytes 40..43).
            auto badPixels = *encoded;
            PatchU32LE(badPixels, 40, 5u);
            const auto pixRes = ZHLN::GUI::DecodeCookedFont(badPixels);
            ZHLN::Test::ExpectFalse(pixRes.has_value());
            if (!pixRes) {
                ZHLN::Test::ExpectEq(pixRes.error(), ZHLN::GUI::FontAssetError::BadDimensions);
            }

            // Truncated payloads and empty spans.
            ZHLN::Test::ExpectFalse(ZHLN::GUI::DecodeCookedFont(std::span<const std::byte>(encoded->data(), encoded->size() - 3)).has_value());
            ZHLN::Test::ExpectFalse(ZHLN::GUI::DecodeCookedFont({}).has_value());

            // Encoder rejects zero dimensions and mismatched coverage length.
            auto zeroDim       = MakeSampleAsset();
            zeroDim.atlasWidth = 0;
            ZHLN::Test::ExpectFalse(ZHLN::GUI::EncodeCookedFont(zeroDim).has_value());
            auto shortCov = MakeSampleAsset();
            shortCov.coverage.pop_back();
            ZHLN::Test::ExpectFalse(ZHLN::GUI::EncodeCookedFont(shortCov).has_value());
            return {};
        }

        std::expected<void, ZHLN::Test::TestFailure> font_atlas_metrics_are_data_driven() {
            // Invalid inputs produce std::nullopt rather than a sentinel FontAtlas.
            ZHLN::Test::ExpectFalse(ZHLN::GUI::BuildFontAtlas(ZHLN::GUI::BakedFontAsset {}).has_value());

            ZHLN::GUI::BakedFontAsset asset = MakeSampleAsset();
            asset.fontSize                  = 0.0f;
            ZHLN::Test::ExpectFalse(ZHLN::GUI::BuildFontAtlas(asset).has_value());
            asset.fontSize = std::numeric_limits<float>::quiet_NaN();
            ZHLN::Test::ExpectFalse(ZHLN::GUI::BuildFontAtlas(asset).has_value());
            asset.fontSize   = 20.0f;
            asset.atlasWidth = 0;
            ZHLN::Test::ExpectFalse(ZHLN::GUI::BuildFontAtlas(asset).has_value());
            asset.atlasWidth = 64;
            asset.glyphs.clear();
            ZHLN::Test::ExpectFalse(ZHLN::GUI::BuildFontAtlas(asset).has_value());

            asset.atlasHeight        = 64;
            asset.baseline           = 15.0f;
            asset.lineHeight         = 24.0f;
            asset.firstCodepoint     = 65;
            asset.glyphs             = {
                ZHLN::GlyphMetric {.x0 = 0.0f, .y0 = 0.0f, .x1 = 0.0f, .y1 = 0.0f, .xoff = 0.0f, .yoff = 0.0f, .xadvance = 5.0f},
                ZHLN::GlyphMetric {.x0 = 0.0f, .y0 = 0.0f, .x1 = 0.0f, .y1 = 0.0f, .xoff = 0.0f, .yoff = 0.0f, .xadvance = 7.0f},
            };
            const auto built         = ZHLN::GUI::BuildFontAtlas(asset);
            if (!ZHLN::Test::ExpectTrue(built.has_value())) {
                return std::unexpected(FontAssetTestError::EncodeFailed);
            }
            const ZHLN::FontAtlas& font = *built;

            // Scale comes from the bake's own pixel height: 10px on a 20px
            // bake is half, never a hardcoded /32.
            ZHLN::Test::ExpectEq(font.ScaleFor(10.0f), 0.5f);
            ZHLN::Test::ExpectEq(font.LineHeight(0.5f), 12.0f);
            ZHLN::Test::ExpectTrue(font.Contains('A'));
            ZHLN::Test::ExpectTrue(font.Contains('B'));
            ZHLN::Test::ExpectFalse(font.Contains('Z'));

            // In-range codepoints index the range; everything else falls to
            // '?' when the range has one and to the first glyph otherwise.
            ZHLN::Test::ExpectEq(font.GlyphAdvance('A', 1.0f), 5.0f);
            ZHLN::Test::ExpectEq(font.GlyphAdvance('B', 1.0f), 7.0f);
            ZHLN::Test::ExpectEq(font.GlyphAdvance('Z', 1.0f), 5.0f);
            ZHLN::Test::ExpectEq(font.GlyphAdvance(200, 1.0f), 5.0f);
            ZHLN::Test::ExpectEq(font.GlyphAdvance('B', 0.5f), 3.5f);

            // Re-range so '?' (63) is glyph 1 (not glyph 0): out-of-range
            // codepoints resolve through '?' rather than glyph 0.
            asset.firstCodepoint     = static_cast<uint32_t>('?') - 1u;
            asset.glyphs             = {
                ZHLN::GlyphMetric {.x0 = 0.0f, .y0 = 0.0f, .x1 = 0.0f, .y1 = 0.0f, .xoff = 0.0f, .yoff = 0.0f, .xadvance = 4.0f},
                ZHLN::GlyphMetric {.x0 = 0.0f, .y0 = 0.0f, .x1 = 0.0f, .y1 = 0.0f, .xoff = 0.0f, .yoff = 0.0f, .xadvance = 9.0f},
            };
            const auto withQuestion  = ZHLN::GUI::BuildFontAtlas(asset);
            if (!ZHLN::Test::ExpectTrue(withQuestion.has_value())) {
                return std::unexpected(FontAssetTestError::EncodeFailed);
            }
            ZHLN::Test::ExpectEq(withQuestion->GlyphAdvance('?', 1.0f), 9.0f);
            ZHLN::Test::ExpectEq(withQuestion->GlyphAdvance('Z', 1.0f), 9.0f);
            return {};
        }

        std::expected<void, ZHLN::Test::TestFailure> embedded_default_bake_is_present() {
            const ZHLN::GUI::BakedFontAsset& baked = ZHLN::GUI::GetDefaultBakedFont();
            if (!ZHLN::Test::ExpectFalse(baked.coverage.empty())) {
                return std::unexpected(FontAssetTestError::BakeMissing);
            }
            ZHLN::Test::ExpectEq(baked.glyphs.size(), 96u);
            ZHLN::Test::ExpectEq(baked.firstCodepoint, 32u);
            // The historical built-in metrics: 32px nominal, 28px baseline,
            // 36px line height -- now carried by the asset instead of by
            // constants scattered through the text code.
            ZHLN::Test::ExpectEq(baked.fontSize, 32.0f);
            ZHLN::Test::ExpectEq(baked.baseline, 28.0f);
            ZHLN::Test::ExpectEq(baked.lineHeight, 36.0f);
            ZHLN::Test::ExpectEq(baked.coverage.size(), static_cast<size_t>(baked.atlasWidth) * baked.atlasHeight);

            // 'A' is never an empty box in the built-in bake.
            const ZHLN::GlyphMetric& glyphA = baked.glyphs['A' - baked.firstCodepoint];
            ZHLN::Test::ExpectGt(glyphA.x1, glyphA.x0);
            ZHLN::Test::ExpectGt(glyphA.y1, glyphA.y0);
            return {};
        }

        std::expected<void, ZHLN::Test::TestFailure> loader_hook_overrides_and_declines() {
            // No loader installed: resolution falls through to the default
            // bake slot / embedded default.
            ZHLN::GUI::UninstallBakedFontLoader();
            ZHLN::Test::ExpectFalse(ZHLN::GUI::HasBakedFontLoader());
            ZHLN::Test::ExpectFalse(ZHLN::GUI::LoadBakedFont().has_value());

            bool engage = true;
            ZHLN::GUI::InstallBakedFontLoader(&SyntheticLoader, &engage);
            ZHLN::Test::ExpectTrue(ZHLN::GUI::HasBakedFontLoader());
            const auto loaded = ZHLN::GUI::LoadBakedFont();
            if (ZHLN::Test::ExpectTrue(loaded.has_value())) {
                ZHLN::Test::ExpectEq(loaded->glyphs.size(), 1u);
                ZHLN::Test::ExpectEq(loaded->glyphs[0].xadvance, 7.0f);
            }

            // A declining loader leaves core's fallbacks in charge.
            engage = false;
            ZHLN::Test::ExpectFalse(ZHLN::GUI::LoadBakedFont().has_value());

            ZHLN::GUI::UninstallBakedFontLoader();
            ZHLN::Test::ExpectFalse(ZHLN::GUI::HasBakedFontLoader());
            return {};
        }
    };
};

} // namespace
