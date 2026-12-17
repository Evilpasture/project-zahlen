// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include <UI/FontLoader.hpp>
#include "FontAtlasData.hpp"
#include <cstddef>
#include <span>
#include <utility>

namespace ZHLN {

FontAtlas::FontAtlas(std::shared_ptr<const Data> data) noexcept: _data(std::move(data)) {}
FontAtlas::~FontAtlas() noexcept                                   = default;
FontAtlas::FontAtlas(const FontAtlas&) noexcept                    = default;
auto FontAtlas::operator=(const FontAtlas&) noexcept -> FontAtlas& = default;
FontAtlas::FontAtlas(FontAtlas&&) noexcept                         = default;
auto FontAtlas::operator=(FontAtlas&&) noexcept -> FontAtlas&      = default;

auto FontAtlas::Texture() const noexcept -> TextureID {
    return _data->texture;
}

auto FontAtlas::FontSize() const noexcept -> float {
    return _data->fontSize;
}

auto FontAtlas::LineHeight(float scale) const noexcept -> float {
    return _data->lineHeight * scale;
}

auto FontAtlas::ScaleFor(float pixels) const noexcept -> float {
    return pixels / _data->fontSize;
}

auto FontAtlas::GlyphCount() const noexcept -> uint32_t {
    return static_cast<uint32_t>(_data->glyphs.size());
}

auto FontAtlas::IsSDF() const noexcept -> bool {
    return _data->isSDF;
}

auto FontAtlas::Contains(uint32_t codepoint) const noexcept -> bool {
    return _data->Contains(codepoint);
}

auto FontAtlas::GlyphAdvance(uint32_t codepoint, float scale) const noexcept -> float {
    return _data->GlyphFor(codepoint).xadvance * scale;
}

} // namespace ZHLN

namespace ZHLN::GUI {

namespace {

struct FontLoaderState {
    BakedFontLoader loader     = nullptr;
    void*           loaderUser = nullptr;
    BakedFontAsset  defaultBake;
    bool            defaultBakeSet = false;
};

auto GetState() noexcept -> FontLoaderState& {
    static FontLoaderState state;
    return state;
}

// NOLINTBEGIN(cppcoreguidelines-avoid-c-arrays, modernize-avoid-c-arrays)
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wc23-extensions"
#endif

constexpr uint8_t kEmbeddedDefaultFontRaw[] = {
#embed <DefaultFont.zfont>
};

#if defined(__clang__)
#pragma clang diagnostic pop
#endif
// NOLINTEND(cppcoreguidelines-avoid-c-arrays, modernize-avoid-c-arrays)

void DecodeEmbeddedDefaultInto(BakedFontAsset& out) {
    const auto* raw = reinterpret_cast<const std::byte*>(kEmbeddedDefaultFontRaw);
    auto        decoded = DecodeCookedFont(std::span<const std::byte>(raw, sizeof(kEmbeddedDefaultFontRaw)));
    if (decoded) {
        out = std::move(*decoded);
    }
}

}

void InstallBakedFontLoader(BakedFontLoader loader, void* user) noexcept {
    auto& state   = GetState();
    state.loader  = loader;
    state.loaderUser = (loader != nullptr) ? user : nullptr;
}

void UninstallBakedFontLoader() noexcept {
    InstallBakedFontLoader(nullptr, nullptr);
}

auto HasBakedFontLoader() noexcept -> bool {
    return GetState().loader != nullptr;
}

auto GetBakedFontLoaderUser() noexcept -> void* {
    return GetState().loaderUser;
}

auto LoadBakedFont() -> std::optional<BakedFontAsset> {
    const auto& state = GetState();
    return state.loader != nullptr ? state.loader(state.loaderUser) : std::nullopt;
}

auto GetDefaultBakedFont() -> const BakedFontAsset& {
    auto& state = GetState();
    if (!state.defaultBakeSet) {
        DecodeEmbeddedDefaultInto(state.defaultBake);
        state.defaultBakeSet = true;
    }
    return state.defaultBake;
}

void SetDefaultBakedFont(BakedFontAsset font) noexcept {
    auto& state          = GetState();
    state.defaultBake    = std::move(font);
    state.defaultBakeSet = true;
}

auto DefaultFontAtlas() -> FontAtlas {
    if (auto atlas = BuildFontAtlas(GetDefaultBakedFont(), TextureID {})) {
        return std::move(*atlas);
    }
    BakedFontAsset fallback;
    fallback.atlasWidth     = 1024;
    fallback.atlasHeight    = 1024;
    fallback.firstCodepoint = 32;
    fallback.fontSize       = 32.0f;
    fallback.baseline       = 28.0f;
    fallback.lineHeight     = 36.0f;
    fallback.isSDF          = true;
    fallback.glyphs.assign(96, GlyphMetric {.x0 = 0.0f, .y0 = 0.0f, .x1 = 0.0f, .y1 = 0.0f, .xoff = 0.0f, .yoff = 0.0f, .xadvance = 18.0f});
    return *FontAtlasAccess::Build(fallback, TextureID {});
}

auto BuildFontAtlas(const BakedFontAsset& asset, TextureID texture) -> std::optional<FontAtlas> {
    return FontAtlasAccess::Build(asset, texture);
}

}
