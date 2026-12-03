// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Zahlen/Core/Description.hpp>
// Same reason as CookError.hpp: the enum below is printed by its consumers.
#include <Zahlen/Core/Reflection/EnumFormat.hpp>
#include <Zahlen/Render/EnvironmentImage.hpp>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string_view>

namespace ZHLN::COM {
struct IAssetFileProvider;
}

namespace ZHLN::FS {
class VirtualFileSystem;
}

namespace ZHLN::AssetCooking {

enum class RadianceAssetError : uint8_t {
    NotFound ZHLN_ANNOTATION(ZHLN::Description<"radiance asset was not in the VFS or on disk"> {}) = 1,
    Truncated ZHLN_ANNOTATION(ZHLN::Description<"radiance blob ends before its payload"> {}),
    BadMagic ZHLN_ANNOTATION(ZHLN::Description<"cooked radiance magic is not ZRD1 or ZRD2"> {}),
    UnsupportedVersion ZHLN_ANNOTATION(ZHLN::Description<"cooked radiance version is not supported"> {}),
    BadHeader ZHLN_ANNOTATION(ZHLN::Description<"Radiance header or prepared metadata is invalid"> {}),
    UnsupportedFormat ZHLN_ANNOTATION(ZHLN::Description<"Radiance format is not 32-bit_rle_rgbe"> {}),
    BadDimensions ZHLN_ANNOTATION(ZHLN::Description<"radiance dimensions are missing, inconsistent, or too large"> {}),
    RleCorrupt ZHLN_ANNOTATION(ZHLN::Description<"Radiance RLE scanline is truncated or inconsistent"> {}),
    LdrDecodeFailed ZHLN_ANNOTATION(ZHLN::Description<"LDR JPEG radiance image could not be decoded"> {}),
};

// Offline/host-side codecs. Detect RGBE .hdr, legacy ZRD1, prepared ZRD2,
// or JPEG by signature. Raw HDR and legacy ZRD1 are conditioned once here;
// JPEG is left unchanged. ZRD2 copies already-prepared data without re-extracting.
[[nodiscard]] auto DecodeRadiance(std::span<const std::byte> bytes) -> std::expected<EnvironmentImage, RadianceAssetError>;

// Convenience for applications that source images from a mounted VFS asset.
// Loading never accesses the host filesystem directly and never happens inside
// RenderSystem: the provider is the host's, and one it never mounted simply
// fails to open.
[[nodiscard]] auto ReadEnvironmentImage(const FS::VirtualFileSystem& vfs, std::string_view virtualPath) -> std::expected<EnvironmentImage, RadianceAssetError>;
[[nodiscard]] auto ReadEnvironmentImage(const COM::IAssetFileProvider& files, std::string_view virtualPath) -> std::expected<EnvironmentImage, RadianceAssetError>;

} // namespace ZHLN::AssetCooking
