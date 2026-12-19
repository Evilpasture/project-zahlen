// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

// Dynamically loadable COM::IAppLayer + COM::IAssetImporter plugin for Source
// BSP maps. Isolates BSP lump reading, VMT/VTF/MDL decoding, and zahlen_image
// behind the COM plugin boundary.

#include <BSP/Assets.hpp>
#include <BSP/PluginOptions.hpp>

#include <Zahlen/COM/IAssetImporter.hpp>
#include <Zahlen/COM/IAssetImporters.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IServiceRegistry.hpp>
#include <Zahlen/COM/ILogger.hpp>
#include <Zahlen/COM/IPlugin.hpp>
#include <Zahlen/Common.h>
#include <Zahlen/Log.hpp>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Core/COM/Contract.hpp>
#include <Zahlen/Core/COM/Ref.hpp>
#include <algorithm>
#include <new>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace {

using namespace ZHLN;

// The one channel this plugin writes to, and it is used in exactly one place:
// IAppLayer::OnStart, where the protocol's COM::Error has to absorb a
// registration refusal. Every IAssetImporter method answers in
// COM::AssetImportError and logs nothing.
inline constexpr std::string_view kPluginLog {"BSP"};

// The reader speaks BSP::Error, the seam speaks COM::AssetImportError. The words
// are matched by meaning, and nothing is written down on the way across: a
// corrupt lump and a feature this build does not implement are different answers
// and both reach the caller as themselves.
[[nodiscard]] constexpr auto ToImportError(const BSP::Error failure) noexcept -> AssetImportError {
    switch (failure) {
        case BSP::Error::FileNotFound:       return AssetImportError::FileNotFound;
        case BSP::Error::UnsupportedVersion: return AssetImportError::UnsupportedFeature;
        case BSP::Error::InvalidArgument:    return AssetImportError::InvalidArgument;
        case BSP::Error::UploadFailed:       return AssetImportError::GraphicsError;
        default:                             return AssetImportError::MalformedAsset;
    }
}

// The upload half answers in COM::Error (the graphics device and the asset
// library are protocol surfaces). Those codes mean one thing here: the asset was
// fine and the device or registry was not.
[[nodiscard]] constexpr auto ToImportError(const COM::Error failure) noexcept -> AssetImportError {
    switch (failure) {
        case COM::Error::NullArgument:
        case COM::Error::InvalidArgument:      return AssetImportError::InvalidArgument;
        case COM::Error::AllocationFailed:     return AssetImportError::AllocationFailed;
        case COM::Error::UnsupportedExtension: return AssetImportError::UnsupportedOptions;
        case COM::Error::NotRegistered:        return AssetImportError::NotRegistered;
        default:                               return AssetImportError::GraphicsError;
    }
}


class BSPPlugin final : public COM::Implements<BSPPlugin, IAppLayer, IAssetImporter> {
  public:
    BSPPlugin() noexcept = default;

    // --- COM::IAppLayer ------------------------------------------------------

    auto OnStart(IEngine* engine) noexcept -> COM::Result<void> override {
        // The host's registry is published on IEngine::Services(): it is where
        // dispatch lives and where a path becomes a format. A plugin started
        // without a registered IAssetImporters (e.g. a tool calling it
        // directly) simply stays unregistered.
        if (engine != nullptr && engine->Services() != nullptr) {
            auto importers = engine->Services()->Query<IAssetImporters>();
            if (importers) {
                if (const auto reg = importers->Register(static_cast<IAssetImporter*>(this)); !reg.HasValue()) {
                    // IAppLayer answers in COM::Error, which cannot say "the
                    // host's registry refused this importer". The cause is
                    // still typed, so this is where its one line is written,
                    // and what crosses is the protocol's code.
                    ILogger::Error(engine->Logger(), WireLogChannel {kPluginLog}, "{}", COM::FormatError(reg.Error()));
                    return COM::Error::SubsystemFailure;
                }
                _importers = std::move(importers);
            }
        }
        return COM::Success;
    }

    auto OnTick(IEngine*, float) noexcept -> COM::Result<void> override {
        return COM::Success;
    }

    auto OnBeforeRender(IEngine*, float) noexcept -> COM::Result<void> override {
        return COM::Success;
    }

    auto OnAfterTick(IEngine*, float) noexcept -> COM::Result<void> override {
        return COM::Success;
    }

    void OnStop(IEngine* engine) noexcept override {
        if (_importers) {
            (void)_importers->Unregister(static_cast<IAssetImporter*>(this));
            _importers = {};
        }
        if (engine != nullptr) {
            if (engine->Graphics() != nullptr) {
                UnloadTextures(engine->Graphics());
            }
        }
    }

    // --- COM::IAssetImporter -------------------------------------------------

    auto FormatName() const noexcept -> COM::StringView override {
        return COM::StringView("bsp");
    }

    auto LoadFromBytes(
        IAssetFileProvider*   files,
        IAssetLibrary*        assets,
        IGraphicsDevice*      graphics,
        ISimulation*          simulation,
        COM::Span<const std::byte> bytes,
        COM::StringView            virtualPath,
        const COM::ChainInNode*    options
    ) noexcept -> COM::Result<uint64_t, AssetImportError> override {
        if (assets == nullptr || graphics == nullptr) {
            return AssetImportError::InvalidArgument;
        }
        if (bytes.size > 0 && bytes.data == nullptr) {
            return AssetImportError::InvalidArgument;
        }
        if (virtualPath.size == 0 || virtualPath.data == nullptr) {
            return AssetImportError::InvalidArgument;
        }

        BSP::AssetOptions assetOpts {};
        if (const auto parsed = ParseOptions(options, assetOpts); !parsed.HasValue()) {
            return ToImportError(parsed.Error());
        }

        // Embedded pakfile entries resolve first; anything the map references
        // but does not embed comes from the host's provider, the only thing
        // that can open a path.
        auto prepared = BSP::DecodeAssets(
            std::span<const std::byte>(bytes.data, bytes.size),
            files != nullptr ? BSP::SourceVFS(*files, assetOpts.import.virtualPrefix) : BSP::SourceVFS {},
            std::string_view(virtualPath.data, virtualPath.size),
            assetOpts.import
        );
        if (!prepared) {
            return ToImportError(prepared.error());
        }
        const auto uploaded = UploadPrepared(*assets, *graphics, simulation, *prepared, assetOpts);
        if (!uploaded.HasValue()) {
            return uploaded.Error();
        }
        return uploaded.Value();
    }

    auto LoadFromVirtualPath(
        IAssetFileProvider* files,
        IAssetLibrary*      assets,
        IGraphicsDevice*    graphics,
        ISimulation*        simulation,
        COM::StringView          virtualPath,
        const COM::ChainInNode*  options
    ) noexcept -> COM::Result<uint64_t, AssetImportError> override {
        if (files == nullptr || assets == nullptr || graphics == nullptr) {
            return AssetImportError::InvalidArgument;
        }
        if (virtualPath.size == 0 || virtualPath.data == nullptr) {
            return AssetImportError::InvalidArgument;
        }

        BSP::AssetOptions assetOpts {};
        if (const auto parsed = ParseOptions(options, assetOpts); !parsed.HasValue()) {
            return ToImportError(parsed.Error());
        }

        auto prepared = BSP::ReadAssets(
            BSP::SourceVFS(*files, assetOpts.import.virtualPrefix),
            std::string_view(virtualPath.data, virtualPath.size),
            assetOpts.import
        );
        if (!prepared) {
            return ToImportError(prepared.error());
        }
        const auto uploaded = UploadPrepared(*assets, *graphics, simulation, *prepared, assetOpts);
        if (!uploaded.HasValue()) {
            return uploaded.Error();
        }
        return uploaded.Value();
    }

    void UnloadTextures(IGraphicsDevice* graphics) noexcept override {
        if (graphics != nullptr) {
            for (const TextureID tex: _ownedTextures) {
                graphics->UnloadTexture(tex);
            }
        }
        _ownedTextures.clear();
    }

  private:
    COM::Ref<IAssetImporters> _importers {};

    static auto ParseOptions(const COM::ChainInNode* options, BSP::AssetOptions& out) noexcept -> COM::Result<void> {
        return COM::DispatchInChain<AssetImportOptions, BSP::PluginImportOptions>(
            options,
            [&]<typename T>(const T& value) noexcept {
                if constexpr (std::is_same_v<T, AssetImportOptions>) {
                    out.buildBLAS             = value.buildBLAS;
                    out.import.buildColliders = value.buildColliders;
                } else if constexpr (std::is_same_v<T, BSP::PluginImportOptions>) {
                    out.import.convertCoordinates   = value.convertCoordinates;
                    out.import.unitScale            = value.unitScale;
                    out.import.includeDisplacements = value.includeDisplacements;
                    out.import.importSkybox         = value.importSkybox;
                    out.import.gatherLights         = value.gatherLights;
                    out.import.buildColliders       = value.buildColliders;
                    if (value.virtualPrefix.data != nullptr && value.virtualPrefix.size > 0) {
                        out.import.virtualPrefix.assign(value.virtualPrefix.data, value.virtualPrefix.size);
                    }
                }
            }
        );
    }

    auto UploadPrepared(
        IAssetLibrary&        assets,
        IGraphicsDevice&      graphics,
        ISimulation*          simulation,
        const BSP::PreparedAssets& prepared,
        const BSP::AssetOptions&   assetOpts
    ) noexcept -> COM::Result<uint64_t, AssetImportError> {
        if (prepared.prefabs.empty()) {
            return AssetImportError::InvalidArgument;
        }
        uint64_t primaryHash = 0;
        for (size_t i = 0; i < prepared.prefabs.size(); ++i) {
            const auto uploaded = BSP::UploadAsset(assets, graphics, simulation, prepared.source, prepared.prefabs[i], assetOpts);
            if (!uploaded) {
                return ToImportError(uploaded.error());
            }
            if (i == 0) {
                primaryHash = uploaded->hash;
            }
            for (const TextureID tex: uploaded->textures) {
                if (tex != TextureID {} &&
                    std::find(_ownedTextures.begin(), _ownedTextures.end(), tex) == _ownedTextures.end()) {
                    _ownedTextures.push_back(tex);
                }
            }
        }
        return primaryHash;
    }

    std::vector<TextureID> _ownedTextures {};
};

} // namespace

namespace ZHLN::COM {

ZHLN_EXPORT auto CreateAppLayerRaw(const ChainInNode* config) noexcept -> Result<IAppLayer*> {
    if (config != nullptr) {
        return config->data == nullptr ? Error::NullArgument : Error::UnsupportedExtension;
    }
    auto* instance = new (std::nothrow) BSPPlugin();
    if (instance == nullptr) {
        return Error::AllocationFailed;
    }
    return static_cast<IAppLayer*>(instance);
}

} // namespace ZHLN::COM

template <>
ZHLN_EXPORT void ZHLN::COM::EntryPointWitness<&ZHLN::COM::CreateAppLayerRaw>::Seal() noexcept {}
