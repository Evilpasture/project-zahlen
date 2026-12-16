// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Flat COM service contract for string-keyed, refcounted GPU texture
// deduplication. Lives outside src/ in plugins/Assets/ (co-hosted alongside
// IAssetLibrary and ISceneResourceCache in zahlen_plugin_assets, or installed
// by the host composition at startup), keeping IGraphicsDevice strictly
// handle-based and free of string keys.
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
//   * Every TextureID handed out by Acquire* is virtualized across graphics
//     device recreation: the cache retains CPU source bytes and automatically
//     re-uploads every live TextureID under its exact same ID via
//     IGraphicsDevice::RegisterTexture() when the device resets. Callers never
//     need DeviceGeneration() or AddDeviceLostCallback for cached textures.

#include <Zahlen/COM/GraphicsTypes.hpp>
#include <Zahlen/COM/Types.hpp>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Core/COM/IObject.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <Zahlen/Core/COM/Types.hpp>
#include <Zahlen/Render/RenderIDs.hpp>
#include <Zahlen/Render/Types.hpp>
#include <cstdint>
#include <ranges>

namespace ZHLN {

struct ITextureCache : COM::IObject {
    // Supported chain: Texture2DCreateInfo (RGBA8_SRGB, RGBA8_UNorm, RGBA16F,
    // RGBA32F). Deduplicates by {name, format, extent, mips, pixelHash} on the
    // active device generation.
    [[nodiscard]] virtual COM::Result<TextureID> AcquireTexture(COM::StringView name, const COM::ChainInNode* chain) noexcept = 0;

    virtual bool RetainTexture(TextureID id) noexcept  = 0;
    virtual void ReleaseTexture(TextureID id) noexcept = 0;

    [[nodiscard]] virtual COM::Result<TextureID> Find(COM::StringView name) const noexcept = 0;

    virtual void SyncDevice() noexcept = 0;
    virtual void ClearCache() noexcept = 0;

    [[nodiscard]] virtual uint32_t CachedCount() const noexcept            = 0;
    [[nodiscard]] virtual uint32_t RefCountOf(TextureID id) const noexcept = 0;

    // --- Inline bridge: compiled in the consumer's TU, never on the wire -----

    [[nodiscard]] auto AcquireTexture(COM::StringView name, const Texture2DCreateInfo& info) noexcept -> COM::Result<TextureID> {
        return AcquireTexture(name, COM::InChain(info));
    }

    template <std::ranges::contiguous_range R>
        requires TexturePixelElement<std::ranges::range_value_t<R>>
    [[nodiscard]] auto AcquireTexture(
        COM::StringView    name,
        Extent2D      extent,
        const R&      pixels,
        TextureFormat format = DefaultTextureFormat<std::ranges::range_value_t<R>>(),
        MipMode       mips   = MipMode::Generate
    ) noexcept -> COM::Result<TextureID> {
        const auto packed = TemplatedDetail::PackTexture2D(extent, pixels, format, mips);
        if (!packed.HasValue()) return packed.Error();
        return AcquireTexture(name, COM::InChain(packed.Value()));
    }

    template <std::ranges::contiguous_range R>
        requires TexturePixelElement<std::ranges::range_value_t<R>>
    [[nodiscard]] auto AcquireTexture(COM::StringView name, Extent2D extent, const R& pixels, MipMode mips) noexcept
        -> COM::Result<TextureID> {
        return AcquireTexture(name, extent, pixels, DefaultTextureFormat<std::ranges::range_value_t<R>>(), mips);
    }

  protected:
    ~ITextureCache() = default;
};

static_assert(COM::AuditInterfaceABI<ITextureCache>(), "ITextureCache violates the COM ABI rules.");

} // namespace ZHLN
