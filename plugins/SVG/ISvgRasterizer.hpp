// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Binary-stable COM capability interface exposed by libzahlen_plugin_svg
// alongside COM::IAppLayer. Hosts include only this header to rasterize SVG
// assets at runtime without linking zahlen_svg or resvg.
//
// Strictly VFS/bytes-only: never reads from the host OS filesystem directly.

#include "SVGTypes.hpp"
#include <Zahlen/COM/IAssetFileProvider.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/Core/COM/ArrayView.hpp>
#include <Zahlen/Core/COM/IObject.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <Zahlen/Core/COM/Types.hpp>
#include <Zahlen/Render/RenderIDs.hpp>
#include <cstdint>
#include <expected>
#include <type_traits>
#include <vector>

namespace ZHLN::SVG {

// Optional COM::InChain payload accepted by libzahlen_plugin_svg's
// CreateAppLayerRaw entry point.
struct PluginConfig {
    float           dpi             = 96.0f;
    float           defaultFontSize = 12.0f;
    COM::StringView defaultFontFamily {};
    COM::StringView serifFamily {};
    COM::StringView sansSerifFamily {};
    COM::StringView cursiveFamily {};
    COM::StringView fantasyFamily {};
    COM::StringView monospaceFamily {};
    COM::StringView languages {};
    ShapeRendering  shapeRendering  = ShapeRendering::GeometricPrecision;
    TextRendering   textRendering   = TextRendering::OptimizeLegibility;
    ImageRendering  imageRendering  = ImageRendering::OptimizeQuality;
};

static_assert(std::is_standard_layout_v<PluginConfig> && std::is_trivially_copyable_v<PluginConfig>);

struct ISvgRasterizer : COM::IObject {
    [[nodiscard]] virtual COM::StringView LibraryVersion() const noexcept = 0;

    [[nodiscard]] virtual COM::Result<Size, Error> MeasureData(
        COM::Span<const uint8_t> svg
    ) const noexcept = 0;

    [[nodiscard]] virtual COM::Result<Size, Error> MeasureVirtualFile(
        COM::IAssetFileProvider* files,
        COM::StringView     virtualPath
    ) const noexcept = 0;

    // Rasterizes RGBA8888 (width * height * 4 bytes) and returns a refcounted
    // view over the plugin-owned pixel buffer. Release any adopted Ref before
    // unloading libzahlen_plugin_svg (RasterizeData / RasterizeVirtualFile copy
    // and release immediately).
    [[nodiscard]] virtual COM::Result<COM::IArrayView<uint8_t>*, Error> RasterizeDataRaw(
        COM::Span<const uint8_t> svg,
        uint32_t                 width,
        uint32_t                 height,
        FitMode                  fit,
        AlphaMode                alpha
    ) const noexcept = 0;

    [[nodiscard]] virtual COM::Result<COM::IArrayView<uint8_t>*, Error> RasterizeVirtualFileRaw(
        COM::IAssetFileProvider* files,
        COM::StringView     virtualPath,
        uint32_t            width,
        uint32_t            height,
        FitMode             fit,
        AlphaMode           alpha
    ) const noexcept = 0;

    // Compiled in the consumer TU, never on the wire. It answers in SVG::Error
    // like the raw call: the only case it adds is a raw call that reports success
    // and hands back no view, which is the plugin violating its own contract and
    // is named ReleasedView rather than guessed at.
    [[nodiscard]] auto RasterizeData(
        COM::Span<const uint8_t> svg,
        uint32_t                 width,
        uint32_t                 height,
        FitMode                  fit,
        AlphaMode                alpha
    ) const -> std::expected<std::vector<uint8_t>, Error> {
        const auto raw = RasterizeDataRaw(svg, width, height, fit, alpha);
        if (!raw.HasValue()) {
            return std::unexpected(raw.Error());
        }
        if (raw.Value() == nullptr) {
            return std::unexpected(Error::ReleasedView);
        }
        return COM::CollectArrayView<uint8_t>(raw.Value());
    }

    [[nodiscard]] auto RasterizeVirtualFile(
        COM::IAssetFileProvider* files,
        COM::StringView     virtualPath,
        uint32_t            width,
        uint32_t            height,
        FitMode             fit,
        AlphaMode           alpha
    ) const -> std::expected<std::vector<uint8_t>, Error> {
        const auto raw = RasterizeVirtualFileRaw(files, virtualPath, width, height, fit, alpha);
        if (!raw.HasValue()) {
            return std::unexpected(raw.Error());
        }
        if (raw.Value() == nullptr) {
            return std::unexpected(Error::ReleasedView);
        }
        return COM::CollectArrayView<uint8_t>(raw.Value());
    }

    // Rasterizes straight-alpha RGBA8888 and uploads directly to `graphics`.
    [[nodiscard]] virtual COM::Result<TextureID, Error> UploadDataTexture(
        COM::IGraphicsDevice*    graphics,
        COM::StringView          name,
        COM::Span<const uint8_t> svg,
        uint32_t                 width,
        uint32_t                 height,
        FitMode                  fit,
        bool                     isSRGB
    ) const noexcept = 0;

    [[nodiscard]] virtual COM::Result<TextureID, Error> UploadVirtualTexture(
        COM::IGraphicsDevice* graphics,
        COM::IAssetFileProvider* files,
        COM::StringView       name,
        COM::StringView       virtualPath,
        uint32_t              width,
        uint32_t              height,
        FitMode               fit,
        bool                  isSRGB
    ) const noexcept = 0;

  protected:
    ~ISvgRasterizer() = default;
};

static_assert(COM::AuditInterfaceABI<ISvgRasterizer>(), "ISvgRasterizer violates the COM ABI rules.");

} // namespace ZHLN::SVG
