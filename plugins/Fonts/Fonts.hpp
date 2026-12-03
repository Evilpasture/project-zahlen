// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

// The production baked-font path. The engine consumes pre-baked atlases only
// (extensions/UI/FontLoader.hpp); this plugin decodes baked assets from bytes
// or from the host's file seam (COM::IAssetFileProvider):
//
//   * fontbm `.fnt` + `.png` pairs (AngelCode BMFont JSON descriptor plus its
//     coverage page), baked offline with fontbm -- no outline font ever
//     reaches the runtime;
//   * cooked 'FNT0' containers (the output of `zcook font`).
//
// Neither LoadBakedFont nor VendoredDefaultFontSource touches the host OS
// filesystem: mounting loose directories or .pak archives is host policy, and
// the host passes the provider it already mounted.

#pragma once

#include <UI/FontLoader.hpp>
#include <Zahlen/Asset/AssetID.hpp>
#include <Zahlen/Core/Description.hpp>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>

namespace ZHLN {
namespace COM {
struct IAssetFileProvider;
struct IGraphicsDevice;
} // namespace COM
} // namespace ZHLN

namespace ZHLN::Fonts {

/// Failures of the BMFont descriptor scan. A `.fnt` that does not describe a
/// bake is data, not a crash.
///
/// Defined here, in the header that publishes the API answering in it: a caller
/// that logs `baked.error()` with `{}` needs the enumerators, not just the name
/// -- `Reflect::kEnumEntries<BMError>` is built from this definition, and a
/// forward declaration would make that instantiation ill-formed (the reflection
/// has nothing to enumerate). FontBMParser.hpp includes this header for it.
enum class BMError : uint8_t {
    Malformed  ZHLN_ANNOTATION(ZHLN::Description<"BMFont descriptor is malformed JSON"> {}) = 1,
    MissingMetrics ZHLN_ANNOTATION(ZHLN::Description<"BMFont descriptor lacks info/common/page/char data"> {}) = 2,
    UnsupportedFormat ZHLN_ANNOTATION(ZHLN::Description<"binary BMFont descriptors are not supported (bake JSON)"> {}) = 3,
    BadPage ZHLN_ANNOTATION(ZHLN::Description<"BMFont coverage page has the wrong dimensions"> {}) = 4,
    TextureUploadFailed ZHLN_ANNOTATION(ZHLN::Description<"The graphics device rejected the atlas texture upload"> {}),
    // The cooked 'FNT0' path decodes through UI::DecodeCookedFont, which answers
    // in FontAssetError (truncated, magic, version, dimensions). Those four are
    // that decoder's codes; what a caller of this plugin switches on is that the
    // container was refused, and the decoder's own log line carries the rest.
    CookedFontRejected ZHLN_ANNOTATION(ZHLN::Description<"The baked 'FNT0' container was refused: truncated, wrong magic, unsupported version, or inconsistent dimensions"> {}),
};

/// Virtual paths queried by LoadBakedFont through COM::IAssetFileProvider.
struct BakedFontSource {
    std::string fntPath = "fonts/default.fnt";
    std::string zfontPath {GUI::kDefaultFontAssetPath};

    // Which source answers first. The default (false) is the shipped layout:
    // the cooked container from the mounted pak, then the fontbm pair.
    bool preferFontbmPair = false;
};

/// Virtual path for the vendored JetBrainsMono NF Regular fontbm descriptor
/// when mounted under the `fonts/` virtual prefix (or packed into data/base.pak).
inline constexpr std::string_view kVendoredFontVirtualPath = "fonts/JetBrainsMonoNerdFontRegular/JetBrainsMonoNerdFont-Regular.json.fnt";

/// Relative location of the vendored font inside a dev checkout so hosts can
/// locate and mount `<resources>/fonts` under the `"fonts"` virtual prefix.
inline constexpr std::string_view kVendoredFontDataRelPath = "resources/fonts/JetBrainsMonoNerdFontRegular/JetBrainsMonoNerdFont-Regular.json.fnt";

/// Pure virtual-path BakedFontSource selecting the vendored JetBrainsMono font
/// before falling back to the cooked default container.
[[nodiscard]] auto VendoredDefaultFontSource() -> BakedFontSource;

/// Pure-bytes decoder for a JSON `.fnt` descriptor paired with its PNG page.
[[nodiscard]] auto DecodeFontBMPair(std::string_view fntJson, std::span<const uint8_t> pagePng)
    -> std::expected<GUI::BakedFontAsset, BMError>;

/// Explicit VFS-only decode through the host's COM::IAssetFileProvider (no OS
/// filesystem access: the provider is the only thing that has one).
[[nodiscard]] auto LoadBakedFont(const COM::IAssetFileProvider& files, const BakedFontSource& source = {})
    -> std::expected<GUI::BakedFontAsset, BMError>;

/// Caller owns the returned texture; unload through the same live device.
[[nodiscard]] auto UploadFontAtlas(COM::IGraphicsDevice& graphics, const GUI::BakedFontAsset& asset)
    -> std::expected<FontAtlas, BMError>;

} // namespace ZHLN::Fonts
