// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// The cooked 'FNT0' `.zfont` container wire format: a fixed 44-byte header,
// `glyphCount` 28-byte glyph records, then `pixelDataSize` bytes of 8-bit
// atlas coverage.
//
// Strictly private to FontCodec.cpp (mirroring the VFS's PakFormat.hpp). Neither the public engine SDK nor
// `FontCodec.hpp` includes or names these structs; `FontBake` and `FontLoader`
// talk exclusively through `GUI::EncodeCookedFont` and `GUI::DecodeCookedFont`.
// Keep in sync with `scripts/gen_default_font.py`.

#include <cstdint>
#include <type_traits>

namespace ZHLN::GUI::FontFormat {

inline constexpr uint32_t kMagic   = 0x30544E46u; // "FNT0"
inline constexpr uint32_t kVersion = 1u;
inline constexpr uint32_t kFlagSDF = 1u << 0;

#pragma pack(push, 1)

struct CookedFontHeader {
    uint32_t magic;
    uint32_t version;
    uint32_t atlasWidth;
    uint32_t atlasHeight;
    uint32_t glyphCount;
    uint32_t firstCodepoint;
    float    fontSize;
    float    baseline;
    float    lineHeight;
    uint32_t flags;
    uint32_t pixelDataSize;
};

struct CookedFontGlyph {
    float x0, y0, x1, y1;
    float xoff, yoff, xadvance;
};

#pragma pack(pop)

static_assert(std::is_standard_layout_v<CookedFontHeader> && std::is_trivially_copyable_v<CookedFontHeader>);
static_assert(std::is_standard_layout_v<CookedFontGlyph> && std::is_trivially_copyable_v<CookedFontGlyph>);
static_assert(sizeof(CookedFontHeader) == 44, "CookedFontHeader is the .zfont header ABI.");
static_assert(sizeof(CookedFontGlyph) == 28, "CookedFontGlyph is the .zfont glyph record ABI.");

} // namespace ZHLN::GUI::FontFormat
