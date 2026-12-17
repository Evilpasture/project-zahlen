// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include <FontCodec/FontCodec.hpp>
#include "FontFormat.hpp"
#include <cstddef>
#include <cstring>
#include <limits>
#include <type_traits>

namespace ZHLN::GUI {

namespace {

static_assert(std::is_standard_layout_v<GlyphMetric> && std::is_trivially_copyable_v<GlyphMetric>);
static_assert(sizeof(FontFormat::CookedFontGlyph) == sizeof(GlyphMetric));
static_assert(offsetof(FontFormat::CookedFontGlyph, x0) == offsetof(GlyphMetric, x0));
static_assert(offsetof(FontFormat::CookedFontGlyph, y0) == offsetof(GlyphMetric, y0));
static_assert(offsetof(FontFormat::CookedFontGlyph, x1) == offsetof(GlyphMetric, x1));
static_assert(offsetof(FontFormat::CookedFontGlyph, y1) == offsetof(GlyphMetric, y1));
static_assert(offsetof(FontFormat::CookedFontGlyph, xoff) == offsetof(GlyphMetric, xoff));
static_assert(offsetof(FontFormat::CookedFontGlyph, yoff) == offsetof(GlyphMetric, yoff));
static_assert(offsetof(FontFormat::CookedFontGlyph, xadvance) == offsetof(GlyphMetric, xadvance));

} // namespace

auto EncodeCookedFont(const BakedFontAsset& asset) -> std::expected<std::vector<std::byte>, FontAssetError> {
    if ((asset.atlasWidth == 0) || (asset.atlasHeight == 0)) {
        return std::unexpected(FontAssetError::BadDimensions);
    }

    const uint64_t texelCount = static_cast<uint64_t>(asset.atlasWidth) * static_cast<uint64_t>(asset.atlasHeight);
    if ((texelCount > std::numeric_limits<uint32_t>::max()) || (asset.coverage.size() != texelCount)) {
        return std::unexpected(FontAssetError::BadDimensions);
    }
    if (asset.glyphs.size() > std::numeric_limits<uint32_t>::max()) {
        return std::unexpected(FontAssetError::BadDimensions);
    }

    const uint64_t glyphBytes = static_cast<uint64_t>(asset.glyphs.size()) * sizeof(FontFormat::CookedFontGlyph);
    if (glyphBytes > (std::numeric_limits<size_t>::max() - sizeof(FontFormat::CookedFontHeader) - asset.coverage.size())) {
        return std::unexpected(FontAssetError::BadDimensions);
    }

    FontFormat::CookedFontHeader header {};
    header.magic          = FontFormat::kMagic;
    header.version        = FontFormat::kVersion;
    header.atlasWidth     = asset.atlasWidth;
    header.atlasHeight    = asset.atlasHeight;
    header.glyphCount     = static_cast<uint32_t>(asset.glyphs.size());
    header.firstCodepoint = asset.firstCodepoint;
    header.fontSize       = asset.fontSize;
    header.baseline       = asset.baseline;
    header.lineHeight     = asset.lineHeight;
    header.flags          = asset.isSDF ? FontFormat::kFlagSDF : 0u;
    header.pixelDataSize  = static_cast<uint32_t>(asset.coverage.size());

    std::vector<std::byte> out(sizeof(header) + static_cast<size_t>(glyphBytes) + asset.coverage.size());
    std::memcpy(out.data(), &header, sizeof(header));
    if (!asset.glyphs.empty()) {
        std::memcpy(out.data() + sizeof(header), asset.glyphs.data(), static_cast<size_t>(glyphBytes));
    }
    std::memcpy(out.data() + sizeof(header) + static_cast<size_t>(glyphBytes), asset.coverage.data(), asset.coverage.size());
    return out;
}

auto DecodeCookedFont(std::span<const std::byte> blob) -> std::expected<BakedFontAsset, FontAssetError> {
    if (blob.size() < sizeof(FontFormat::CookedFontHeader)) {
        return std::unexpected(FontAssetError::Truncated);
    }

    FontFormat::CookedFontHeader header {};
    std::memcpy(&header, blob.data(), sizeof(header));

    if (header.magic != FontFormat::kMagic) {
        return std::unexpected(FontAssetError::BadMagic);
    }
    if (header.version != FontFormat::kVersion) {
        return std::unexpected(FontAssetError::UnsupportedVersion);
    }
    if ((header.atlasWidth == 0) || (header.atlasHeight == 0)) {
        return std::unexpected(FontAssetError::BadDimensions);
    }

    const uint64_t texelCount = static_cast<uint64_t>(header.atlasWidth) * static_cast<uint64_t>(header.atlasHeight);
    if (header.pixelDataSize != texelCount) {
        return std::unexpected(FontAssetError::BadDimensions);
    }

    const uint64_t glyphBytes = static_cast<uint64_t>(header.glyphCount) * sizeof(FontFormat::CookedFontGlyph);
    const uint64_t needed     = sizeof(FontFormat::CookedFontHeader) + glyphBytes + header.pixelDataSize;
    if (blob.size() != needed) {
        return std::unexpected(FontAssetError::Truncated);
    }

    BakedFontAsset asset;
    asset.atlasWidth     = header.atlasWidth;
    asset.atlasHeight    = header.atlasHeight;
    asset.firstCodepoint = header.firstCodepoint;
    asset.fontSize       = header.fontSize;
    asset.baseline       = header.baseline;
    asset.lineHeight     = header.lineHeight;
    asset.isSDF          = (header.flags & FontFormat::kFlagSDF) != 0;

    asset.glyphs.resize(header.glyphCount);
    if (header.glyphCount > 0) {
        std::memcpy(asset.glyphs.data(), blob.data() + sizeof(FontFormat::CookedFontHeader), static_cast<size_t>(glyphBytes));
    }

    const auto* pixels = reinterpret_cast<const uint8_t*>(blob.data() + sizeof(FontFormat::CookedFontHeader) + glyphBytes);
    asset.coverage.assign(pixels, pixels + header.pixelDataSize);

    return asset;
}

} // namespace ZHLN::GUI
