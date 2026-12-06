// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Flat COM service contract for string-keyed, refcounted GPU texture
// deduplication. Lives outside src/ in plugins/Assets/ (co-hosted alongside
// IAssetLibrary and ISceneResourceCache in zahlen_plugin_assets, or installed
// in static hosts via Assets::EnsureTextureCache(engine)), keeping
// IGraphicsDevice strictly handle-based and free of string keys.
//
// Semantics:
//   * Acquire* requires a non-empty `name`. Identical {name, format, extent,
//     generateMips, pixel content} on the active device generation increments
//     the existing entry's refcount and returns its TextureID without uploading.
//   * Re-acquiring an existing `name` with different content, extent, format,
//     or mip flag uploads a new anonymous TextureID first (leaving the previous
//     entry untouched if validation or upload fails), replaces the name mapping,
//     and retires the old TextureID until all existing holders ReleaseTexture() it.
//   * Every successful Acquire* or RetainTexture() must be balanced by
//     ReleaseTexture(). When an entry's refcount drops to zero on the active
//     device generation, IGraphicsDevice::UnloadTexture() is invoked automatically.
//   * On graphics device recreation, SyncDevice() clears stale handles without
//     calling UnloadTexture() on the new device.

#include <Zahlen/COM/Types.hpp>
#include <Zahlen/Core/COM/IObject.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <Zahlen/Core/COM/Types.hpp>
#include <Zahlen/Math/Vec4.hpp>
#include <Zahlen/Render/RenderIDs.hpp>
#include <Zahlen/Render/Types.hpp>
#include <cstddef>
#include <cstdint>
#include <span>

namespace ZHLN::COM {

struct ITextureCache : IObject {
    [[nodiscard]] virtual Result<TextureID> AcquireTexture(
        StringView            name,
        Extent2D              extent,
        Span<const std::byte> rgba8,
        bool                  isSRGB,
        bool                  generateMips
    ) noexcept = 0;

    [[nodiscard]] virtual Result<TextureID> AcquireHDRTexture(
        StringView        name,
        Extent2D          extent,
        Span<const float> rgbaFloats,
        bool              generateMips
    ) noexcept = 0;

    [[nodiscard]] virtual Result<TextureID> AcquireHDRTexture16F(
        StringView           name,
        Extent2D             extent,
        Span<const uint16_t> rgba16f,
        bool                 generateMips
    ) noexcept = 0;

    virtual bool RetainTexture(TextureID id) noexcept  = 0;
    virtual void ReleaseTexture(TextureID id) noexcept = 0;

    [[nodiscard]] virtual Result<TextureID> Find(StringView name) const noexcept = 0;

    virtual void SyncDevice() noexcept = 0;
    virtual void ClearCache() noexcept = 0;

    [[nodiscard]] virtual uint32_t CachedCount() const noexcept            = 0;
    [[nodiscard]] virtual uint32_t RefCountOf(TextureID id) const noexcept = 0;

    // --- Inline convenience overloads (never on the wire) --------------------

    [[nodiscard]] auto AcquireTexture(StringView name, Extent2D extent, Span<const std::byte> rgba8) noexcept
        -> Result<TextureID> {
        return AcquireTexture(name, extent, rgba8, true, true);
    }
    [[nodiscard]] auto AcquireTexture(StringView name, Extent2D extent, Span<const std::byte> rgba8, bool isSRGB) noexcept
        -> Result<TextureID> {
        return AcquireTexture(name, extent, rgba8, isSRGB, true);
    }
    [[nodiscard]] auto AcquireTexture(
        StringView name, Extent2D extent, std::span<const uint8_t> rgba8, bool isSRGB = true, bool generateMips = true
    ) noexcept -> Result<TextureID> {
        const auto bytes = std::as_bytes(rgba8);
        return AcquireTexture(name, extent, Span<const std::byte>(bytes.data(), bytes.size()), isSRGB, generateMips);
    }
    [[nodiscard]] auto AcquireTexture(
        StringView name, Extent2D extent, std::span<const uint32_t> rgba8, bool isSRGB = true, bool generateMips = true
    ) noexcept -> Result<TextureID> {
        const auto bytes = std::as_bytes(rgba8);
        return AcquireTexture(name, extent, Span<const std::byte>(bytes.data(), bytes.size()), isSRGB, generateMips);
    }
    [[nodiscard]] auto AcquireHDRTexture(StringView name, Extent2D extent, Span<const float> rgbaFloats) noexcept
        -> Result<TextureID> {
        return AcquireHDRTexture(name, extent, rgbaFloats, false);
    }
    [[nodiscard]] auto AcquireHDRTexture(
        StringView name, Extent2D extent, Span<const FVec4> rgba32f, bool generateMips = false
    ) noexcept -> Result<TextureID> {
        return AcquireHDRTexture(
            name, extent, Span<const float>(rgba32f.data ? &rgba32f.data->x : nullptr, rgba32f.size * 4), generateMips
        );
    }
    [[nodiscard]] auto AcquireHDRTexture16F(StringView name, Extent2D extent, Span<const uint16_t> rgba16f) noexcept
        -> Result<TextureID> {
        return AcquireHDRTexture16F(name, extent, rgba16f, false);
    }

  protected:
    ~ITextureCache() = default;
};

static_assert(AuditInterfaceABI<ITextureCache>(), "ITextureCache violates the COM ABI rules.");

} // namespace ZHLN::COM
