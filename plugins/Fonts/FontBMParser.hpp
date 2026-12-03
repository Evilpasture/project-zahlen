// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

// Internal BMFont parser -- NOT part of the public zahlen_fonts API.
//
// The public header <Fonts/Fonts.hpp> exposes BakedFontSource, the explicit
// decode/upload helpers and the error enum those helpers answer in (a caller
// that logs `baked.error()` formats it, so the enumerators are part of the
// published API). Everything that understands BMFont lives here: the char
// record, the parsed descriptor and the two functions that turn (descriptor
// JSON, RGBA page) into core's BakedFontAsset.
//
// Only JSON .fnt is supported (fontbm --data-format json, the default of
// scripts/fontbm.sh). Legacy AngelCode text format is not supported.
// Parsing uses the existing plugins/json reflection library (simdjson), not
// manual flag/state C-style scanning.

#pragma once

#include "Fonts.hpp"

#include <Zahlen/Core/Description.hpp>
#include <Zahlen/Core/Reflection.hpp>
#include <UI/FontLoader.hpp>
#include <json/JSONSchema.hpp>

#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ZHLN::Fonts {

/// One `char` record: where the glyph's coverage sits in the page and how the
/// pen moves past it.
struct BMChar {
    uint32_t id       = 0;
    float    x        = 0.0f;
    float    y        = 0.0f;
    float    width    = 0.0f;
    float    height   = 0.0f;
    float    xoffset  = 0.0f;
    float    yoffset  = 0.0f;
    float    xadvance = 0.0f;
};

/// Parsed BMFont JSON descriptor (the `.fnt` fontbm writes as JSON).
struct BMDescriptor {
    float    fontSize    = 32.0f; // `info size`
    float    baseline    = 0.0f;  // `common base` (top of line box to baseline)
    float    lineHeight  = 0.0f;  // `common lineHeight`
    uint32_t atlasWidth  = 0;     // `common scaleW`
    uint32_t atlasHeight = 0;     // `common scaleH`
    std::string          pageFile; // pages[0], relative to the descriptor
    std::vector<BMChar> chars;
};

// --- Reflection types for JSON (the schema is the struct) -------------------
// These mirror the BMFont JSON spec (load-bmfont/json-spec.md, bmfont2json).
// Field names are the JSON keys, so the type is the schema. Extra JSON keys
// (face, bold, kernings, etc.) are ignored via omitEmpty.

namespace Json {

struct Info {
    float size = 0.0f;
};

struct Common {
    float    lineHeight = 0.0f;
    float    base       = 0.0f;
    uint32_t scaleW     = 0;
    uint32_t scaleH     = 0;
};

struct Page {
    std::string file;
};

struct Char {
    uint32_t id       = 0;
    float    x        = 0.0f;
    float    y        = 0.0f;
    float    width    = 0.0f;
    float    height   = 0.0f;
    float    xoffset  = 0.0f;
    float    yoffset  = 0.0f;
    float    xadvance = 0.0f;
    uint32_t page     = 0;
    uint32_t chnl     = 0;
};

struct Document {
    std::vector<Page> pages;
    std::vector<Char> chars;
    Info              info;
    Common            common;
};

} // namespace Json

// Page can be either a string ("sheet.png") or an object {"file":"sheet.png"}.
// Provide a custom GetValue that handles both, so reflection can parse
// pages as vector<Page> regardless of which form fontbm emitted.

} // namespace ZHLN::Fonts

namespace ZHLN::ReflectJSON {

template <>
inline auto GetValue<ZHLN::Fonts::Json::Page>(ValueReader reader, Options options)
    -> std::expected<ZHLN::Fonts::Json::Page, ZHLN::JSONError> {
    // Try string first: pages: ["sheet.png"]
    if (auto s = reader.GetString(); s.has_value()) {
        return ZHLN::Fonts::Json::Page{std::string(*s)};
    }
    // Otherwise object: pages: [{"file":"sheet.png"}] or {"id":0,"file":"..."}
    ZHLN::Fonts::Json::Page page;
    auto parsed = ParseObject<ZHLN::Fonts::Json::Page>(reader, options);
    if (!parsed.has_value()) {
        return std::unexpected(parsed.error());
    }
    return *parsed;
}

} // namespace ZHLN::ReflectJSON

namespace ZHLN::Fonts {

/// Scans a BMFont JSON descriptor (fontbm --data-format json). Binary and
/// legacy text descriptors are rejected.
[[nodiscard]] auto ParseBMDescriptor(std::string_view text) -> std::expected<BMDescriptor, BMError>;

/// Composes the core bake from a parsed descriptor and its coverage page.
[[nodiscard]] auto AssembleBakedFont(const BMDescriptor& desc, std::span<const uint8_t> rgba8)
    -> std::expected<GUI::BakedFontAsset, BMError>;

} // namespace ZHLN::Fonts
