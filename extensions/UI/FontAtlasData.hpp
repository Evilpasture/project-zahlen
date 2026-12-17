// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Private representation of `ZHLN::FontAtlas`, shared only between
// `extensions/UI/FontLoader.cpp` and `extensions/UI/Text.cpp`.

#include <FontCodec/FontCodec.hpp>
#include <UI/Font.hpp>
#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace ZHLN {

struct [[gnu::visibility("hidden")]] FontAtlas::Data {
    TextureID                texture {};
    float                    atlasWidth     = 1024.0f;
    float                    atlasHeight    = 1024.0f;
    float                    fontSize       = 32.0f;
    float                    baseline       = 28.0f;
    float                    lineHeight     = 36.0f;
    bool                     isSDF          = true;
    uint32_t                 firstCodepoint = 32;
    std::vector<GlyphMetric> glyphs;

    [[nodiscard]] auto Contains(uint32_t codepoint) const noexcept -> bool {
        return (codepoint >= firstCodepoint) && ((codepoint - firstCodepoint) < glyphs.size());
    }

    [[nodiscard]] auto GlyphFor(uint32_t codepoint) const noexcept -> const GlyphMetric& {
        if (Contains(codepoint)) {
            return glyphs[codepoint - firstCodepoint];
        }
        const auto fallback = static_cast<uint32_t>('?');
        if (Contains(fallback)) {
            return glyphs[fallback - firstCodepoint];
        }
        return glyphs[0];
    }
};

namespace GUI {

struct [[gnu::visibility("hidden")]] FontAtlasAccess {
    [[nodiscard]] static auto Build(const BakedFontAsset& asset, TextureID texture) -> std::optional<FontAtlas> {
        if (asset.glyphs.empty() || !std::isfinite(asset.fontSize) || !(asset.fontSize > 0.0f) || (asset.atlasWidth == 0) || (asset.atlasHeight == 0)) {
            return std::nullopt;
        }
        auto data            = std::make_shared<FontAtlas::Data>();
        data->texture        = texture;
        data->atlasWidth     = static_cast<float>(asset.atlasWidth);
        data->atlasHeight    = static_cast<float>(asset.atlasHeight);
        data->fontSize       = asset.fontSize;
        data->baseline       = asset.baseline;
        data->lineHeight     = asset.lineHeight;
        data->isSDF          = asset.isSDF;
        data->firstCodepoint = asset.firstCodepoint;
        data->glyphs         = asset.glyphs;
        return FontAtlas(std::move(data));
    }

    [[nodiscard]] static auto Read(const FontAtlas& atlas) noexcept -> const FontAtlas::Data& {
        return *atlas._data;
    }
};

} // namespace GUI

} // namespace ZHLN
