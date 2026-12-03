// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

// Dynamically loadable COM::IAppLayer + SVG::ISvgRasterizer plugin. Seals
// resvg (Rust) behind a runtime .so boundary so hosts can rasterize SVGs or
// upload SVG textures without a compile/link dependency on resvg.
//
// Strictly VFS/bytes-only: never reads from the host OS filesystem directly.

#include <SVG/ISvgRasterizer.hpp>
#include <SVG/SVG.hpp>

#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IPlugin.hpp>
#include <Zahlen/Common.h>
#include <Zahlen/Log.hpp>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Core/COM/Contract.hpp>
#include <Zahlen/COM/PluginServices.hpp>
#include <cstring>
#include <new>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>

namespace {

using namespace ZHLN;

// This plugin answers in its own vocabulary; the protocol's SubsystemFailure
// promises that the reason is in the log, so the typed code is written here
// while it is still typed. `what` names the call that refused.
template <typename E>
    requires std::is_enum_v<E>
auto Refuse(E cause) noexcept -> COM::Error {
    ZHLN::Log<ZHLN::LogSeverity::Error>(ZHLN::LogChannel {"SVG"}, "{}", COM::FormatError(cause));
    return COM::Error::SubsystemFailure;
}

[[nodiscard]] auto CopyView(COM::StringView view) -> std::string {
    if (view.data == nullptr || view.size == 0) {
        return {};
    }
    return std::string(view.data, view.size);
}

[[nodiscard]] auto BuildOptions(const SVG::PluginConfig& cfg) -> SVG::Options {
    SVG::Options opts {};
    opts.dpi               = cfg.dpi;
    opts.defaultFontSize   = cfg.defaultFontSize;
    opts.defaultFontFamily = CopyView(cfg.defaultFontFamily);
    opts.serifFamily       = CopyView(cfg.serifFamily);
    opts.sansSerifFamily   = CopyView(cfg.sansSerifFamily);
    opts.cursiveFamily     = CopyView(cfg.cursiveFamily);
    opts.fantasyFamily     = CopyView(cfg.fantasyFamily);
    opts.monospaceFamily   = CopyView(cfg.monospaceFamily);
    opts.languages         = CopyView(cfg.languages);
    opts.shapeRendering    = cfg.shapeRendering;
    opts.textRendering     = cfg.textRendering;
    opts.imageRendering    = cfg.imageRendering;
    return opts;
}

class SvgPlugin final : public COM::Implements<SvgPlugin, COM::IAppLayer, SVG::ISvgRasterizer> {
  public:
    explicit SvgPlugin(const SVG::Options& options)
        : _rasterizer(options) {}

    // --- COM::IAppLayer ------------------------------------------------------

    auto OnStart(COM::IEngine*) noexcept -> COM::Result<void> override {
        return COM::Success;
    }

    auto OnTick(COM::IEngine*, float) noexcept -> COM::Result<void> override {
        return COM::Success;
    }

    auto OnBeforeRender(COM::IEngine*, float) noexcept -> COM::Result<void> override {
        return COM::Success;
    }

    auto OnAfterTick(COM::IEngine*, float) noexcept -> COM::Result<void> override {
        return COM::Success;
    }

    void OnStop(COM::IEngine*) noexcept override {}

    // --- SVG::ISvgRasterizer -------------------------------------------------

    auto LibraryVersion() const noexcept -> COM::StringView override {
        return COM::StringView(SVG::LibraryVersion());
    }

    auto MeasureData(COM::Span<const uint8_t> svg) const noexcept -> COM::Result<SVG::Size> override {
        if (svg.size > 0 && svg.data == nullptr) {
            return COM::Error::NullArgument;
        }
        const auto doc = _rasterizer.LoadData(std::span<const uint8_t>(svg.data, svg.size));
        if (!doc) {
            return Refuse(doc.error());
        }
        return doc->NativeSize();
    }

    auto MeasureVirtualFile(COM::IAssetFileProvider* files, COM::StringView virtualPath) const noexcept -> COM::Result<SVG::Size> override {
        if (files == nullptr) {
            return COM::Error::NullArgument;
        }
        if (virtualPath.data == nullptr || virtualPath.size == 0) {
            return COM::Error::InvalidArgument;
        }
        const auto doc = _rasterizer.LoadVirtual(*files, std::string_view(virtualPath.data, virtualPath.size));
        if (!doc) {
            return Refuse(doc.error());
        }
        return doc->NativeSize();
    }

    auto RasterizeDataRaw(
        COM::Span<const uint8_t> svg,
        uint32_t                 width,
        uint32_t                 height,
        SVG::FitMode             fit,
        SVG::AlphaMode           alpha
    ) const noexcept -> COM::Result<COM::IArrayView<uint8_t>*> override {
        if (svg.size > 0 && svg.data == nullptr) {
            return COM::Error::NullArgument;
        }
        if (width == 0 || height == 0) {
            return COM::Error::InvalidArgument;
        }
        auto raster = _rasterizer.RasterizeData(std::span<const uint8_t>(svg.data, svg.size), width, height, fit, alpha);
        if (!raster) {
            return Refuse(raster.error());
        }
        return COM::MakeArrayView<uint8_t>(std::move(raster->pixels));
    }

    auto RasterizeVirtualFileRaw(
        COM::IAssetFileProvider* files,
        COM::StringView     virtualPath,
        uint32_t            width,
        uint32_t            height,
        SVG::FitMode        fit,
        SVG::AlphaMode      alpha
    ) const noexcept -> COM::Result<COM::IArrayView<uint8_t>*> override {
        if (files == nullptr) {
            return COM::Error::NullArgument;
        }
        if (virtualPath.data == nullptr || virtualPath.size == 0) {
            return COM::Error::InvalidArgument;
        }
        if (width == 0 || height == 0) {
            return COM::Error::InvalidArgument;
        }
        auto raster = _rasterizer.RasterizeVirtual(*files, std::string_view(virtualPath.data, virtualPath.size), width, height, fit, alpha);
        if (!raster) {
            return Refuse(raster.error());
        }
        return COM::MakeArrayView<uint8_t>(std::move(raster->pixels));
    }

    auto UploadDataTexture(
        COM::IGraphicsDevice*    graphics,
        COM::StringView          name,
        COM::Span<const uint8_t> svg,
        uint32_t                 width,
        uint32_t                 height,
        SVG::FitMode             fit,
        bool                     isSRGB
    ) const noexcept -> COM::Result<TextureID> override {
        if (graphics == nullptr || (svg.size > 0 && svg.data == nullptr)) {
            return COM::Error::NullArgument;
        }
        const auto raster = _rasterizer.RasterizeData(
            std::span<const uint8_t>(svg.data, svg.size), width, height, fit, SVG::AlphaMode::Straight
        );
        if (!raster) {
            return Refuse(raster.error());
        }
        return graphics->CreateNamedTexture(name, Extent2D {raster->width, raster->height}, std::as_bytes(std::span(raster->pixels)), isSRGB);
    }

    auto UploadVirtualTexture(
        COM::IGraphicsDevice* graphics,
        COM::IAssetFileProvider* files,
        COM::StringView       name,
        COM::StringView       virtualPath,
        uint32_t              width,
        uint32_t              height,
        SVG::FitMode          fit,
        bool                  isSRGB
    ) const noexcept -> COM::Result<TextureID> override {
        if (graphics == nullptr || files == nullptr) {
            return COM::Error::NullArgument;
        }
        if (virtualPath.data == nullptr || virtualPath.size == 0) {
            return COM::Error::InvalidArgument;
        }
        const auto raster = _rasterizer.RasterizeVirtual(
            *files, std::string_view(virtualPath.data, virtualPath.size), width, height, fit, SVG::AlphaMode::Straight
        );
        if (!raster) {
            return Refuse(raster.error());
        }
        return graphics->CreateNamedTexture(name, Extent2D {raster->width, raster->height}, std::as_bytes(std::span(raster->pixels)), isSRGB);
    }

  private:
    SVG::Rasterizer _rasterizer;
};

} // namespace

namespace ZHLN::COM {

ZHLN_EXPORT auto CreateAppLayerRaw(const ChainInNode* config) noexcept -> Result<IAppLayer*> {
    ZHLN::SVG::PluginConfig parsed {};
    [[maybe_unused]] PluginServices services {};
    const auto              checked = DispatchInChain<ZHLN::SVG::PluginConfig, PluginServices>(
        config,
        [&]<typename T>(const T& value) noexcept {
            if constexpr (std::is_same_v<T, PluginServices>) {
                services = value;
            } else {
                parsed = value;
            }
        });
    if (!checked.HasValue()) {
        return checked.Error();
    }
    auto* instance = new (std::nothrow) SvgPlugin(BuildOptions(parsed));
    if (instance == nullptr) {
        return Error::AllocationFailed;
    }
    return static_cast<IAppLayer*>(instance);
}

} // namespace ZHLN::COM

template <>
ZHLN_EXPORT void ZHLN::COM::EntryPointWitness<&ZHLN::COM::CreateAppLayerRaw>::Seal() noexcept {}
