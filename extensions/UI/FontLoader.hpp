// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <FontCodec/FontCodec.hpp>
#include <UI/Font.hpp>
#include <Zahlen/Common.h>
#include <Zahlen/Render/RenderIDs.hpp>
#include <optional>
#include <string_view>

namespace ZHLN::GUI {

inline constexpr std::string_view kDefaultFontAssetPath = "fonts/default.zfont";

using BakedFontLoader = auto (*)(void* user) -> std::optional<BakedFontAsset>;

ZHLN_STATIC_API void               InstallBakedFontLoader(BakedFontLoader loader, void* user) noexcept;
ZHLN_STATIC_API void               UninstallBakedFontLoader() noexcept;
[[nodiscard]] ZHLN_STATIC_API auto HasBakedFontLoader() noexcept -> bool;
[[nodiscard]] ZHLN_STATIC_API auto GetBakedFontLoaderUser() noexcept -> void*;

[[nodiscard]] ZHLN_STATIC_API auto LoadBakedFont() -> std::optional<BakedFontAsset>;

[[nodiscard]] ZHLN_STATIC_API auto GetDefaultBakedFont() -> const BakedFontAsset&;

ZHLN_STATIC_API void SetDefaultBakedFont(BakedFontAsset font) noexcept;

// Returns a valid FontAtlas built from GetDefaultBakedFont(), or a synthesized
// printable-ASCII fallback if the default bake is empty or invalid.
[[nodiscard]] ZHLN_STATIC_API auto DefaultFontAtlas() -> FontAtlas;

// Builds an immutable FontAtlas from a baked asset. Returns std::nullopt when
// the asset has no glyphs, a non-positive/non-finite fontSize, or zero atlas
// dimensions.
[[nodiscard]] ZHLN_STATIC_API auto BuildFontAtlas(const BakedFontAsset& asset, TextureID texture = TextureID {}) -> std::optional<FontAtlas>;

}
