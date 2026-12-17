// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Encoding and decoding cooked 'FNT0' `.zfont` containers without exposing
// their wire layout (`extensions/FontCodec/FontFormat.hpp`, private to
// `FontCodec.cpp`). `GlyphMetric` and `BakedFontAsset` are the ingestion PODs
// shared between offline baking (`AssetCooking::BakeFont`), BMFont parsing
// (`Fonts::DecodeFontBMPair`), and atlas construction (`GUI::BuildFontAtlas`).

#include <Zahlen/Common.h>
#include <Zahlen/Core/Description.hpp>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <vector>

namespace ZHLN {

struct GlyphMetric {
    float x0, y0, x1, y1;
    float xoff, yoff, xadvance;
};

} // namespace ZHLN

namespace ZHLN::GUI {

enum class FontAssetError : uint8_t {
    Truncated          ZHLN_ANNOTATION(ZHLN::Description<"cooked font blob ends before its payload"> {})                        = 1,
    BadMagic           ZHLN_ANNOTATION(ZHLN::Description<"cooked font magic is not 'FNT0'"> {})                                 = 2,
    UnsupportedVersion ZHLN_ANNOTATION(ZHLN::Description<"cooked font version is not supported"> {})                            = 3,
    BadDimensions      ZHLN_ANNOTATION(ZHLN::Description<"cooked font atlas dimensions or coverage size are inconsistent"> {})  = 4,
};

struct BakedFontAsset {
    std::vector<uint8_t>     coverage;
    std::vector<GlyphMetric> glyphs;
    uint32_t                 atlasWidth     = 0;
    uint32_t                 atlasHeight    = 0;
    uint32_t                 firstCodepoint = 32;
    float                    fontSize       = 32.0f;
    float                    baseline       = 28.0f;
    float                    lineHeight     = 36.0f;
    bool                     isSDF          = true;
};

[[nodiscard]] ZHLN_STATIC_API auto EncodeCookedFont(const BakedFontAsset& asset) -> std::expected<std::vector<std::byte>, FontAssetError>;

[[nodiscard]] ZHLN_STATIC_API auto DecodeCookedFont(std::span<const std::byte> blob) -> std::expected<BakedFontAsset, FontAssetError>;

} // namespace ZHLN::GUI
