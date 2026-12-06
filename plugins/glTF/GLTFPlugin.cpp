// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

// Dynamically loadable COM::IAppLayer + COM::IAssetImporter plugin for glTF 2.0
// (.gltf / .glb). Isolates cgltf, stb_image (zahlen_image), and simdjson
// (zahlen_serialization) behind the COM plugin boundary so hosts can import
// glTF assets without linking third-party format libraries.

#include <glTF/GLTFAssets.hpp>

#include <Zahlen/COM/IAssetImporter.hpp>
#include <Zahlen/COM/IAssetImporters.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IServiceRegistry.hpp>
#include <Zahlen/COM/LoggerView.hpp>
#include <Zahlen/COM/IPlugin.hpp>
#include <Zahlen/Common.h>
#include <Zahlen/Log.hpp>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Core/COM/Contract.hpp>
#include <Zahlen/Core/COM/Ref.hpp>
#include <algorithm>
#include <new>
#include <span>
#include <string_view>
#include <type_traits>
#include <vector>

namespace {

using namespace ZHLN;

// The one channel this plugin writes to, used in exactly one place:
// IAppLayer::OnStart, where COM::Error has to absorb a registration refusal.
// Every IAssetImporter method answers in COM::AssetImportError and logs nothing.
inline constexpr std::string_view kPluginLog {"glTF"};

// The importer speaks GLTF::ImportError, the seam speaks COM::AssetImportError.
// A parse failure and a refused upload are different facts, and both reach the
// caller as themselves -- no line is written on the way across.
[[nodiscard]] constexpr auto ToImportError(const GLTF::ImportError failure) noexcept -> COM::AssetImportError {
    switch (failure) {
        case GLTF::ImportError::ParseFailed:       return COM::AssetImportError::MalformedAsset;
        case GLTF::ImportError::FileNotFound:      return COM::AssetImportError::FileNotFound;
        case GLTF::ImportError::BufferReadFailed:  return COM::AssetImportError::FileUnreadable;
        case GLTF::ImportError::InvalidDocument:   return COM::AssetImportError::MalformedAsset;
        case GLTF::ImportError::UploadRejected:    return COM::AssetImportError::GraphicsError;
        case GLTF::ImportError::PrefabNotCached:   return COM::AssetImportError::GraphicsError;
        case GLTF::ImportError::UploadFailed:      return COM::AssetImportError::TextureUploadFailed;
    }
    return COM::AssetImportError::MalformedAsset;
}

[[nodiscard]] constexpr auto ToImportError(const COM::Error failure) noexcept -> COM::AssetImportError {
    switch (failure) {
        case COM::Error::NullArgument:
        case COM::Error::InvalidArgument:      return COM::AssetImportError::InvalidArgument;
        case COM::Error::AllocationFailed:     return COM::AssetImportError::AllocationFailed;
        case COM::Error::UnsupportedExtension: return COM::AssetImportError::UnsupportedOptions;
        case COM::Error::NotRegistered:        return COM::AssetImportError::NotRegistered;
        default:                               return COM::AssetImportError::GraphicsError;
    }
}


class GLTFPlugin final : public COM::Implements<GLTFPlugin, COM::IAppLayer, COM::IAssetImporter> {
  public:
    GLTFPlugin() noexcept = default;

    // --- COM::IAppLayer ------------------------------------------------------

    auto OnStart(COM::IEngine* engine) noexcept -> COM::Result<void> override {
        // The host's registry is published on IEngine::Services(): it is where
        // dispatch lives and where a path becomes a format. A plugin started
        // without a registered IAssetImporters (e.g. a tool calling it
        // directly) simply stays unregistered.
        if (engine != nullptr && engine->Services() != nullptr) {
            auto importers = engine->Services()->Query<COM::IAssetImporters>();
            if (importers) {
                if (const auto reg = importers->Register(static_cast<COM::IAssetImporter*>(this)); !reg.HasValue()) {
                    // COM::Error has no word for a registry refusal; the cause
                    // is still typed here, so this is where its one line is written.
                    COM::LoggerView {engine->Logger(), kPluginLog}.Error("{}", COM::FormatError(reg.Error()));
                    return COM::Error::SubsystemFailure;
                }
                _importers = std::move(importers);
            }
        }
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

    void OnStop(COM::IEngine* engine) noexcept override {
        if (_importers) {
            (void)_importers->Unregister(static_cast<COM::IAssetImporter*>(this));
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
        return COM::StringView("gltf");
    }

    auto LoadFromBytes(
        COM::IAssetFileProvider*   files,
        COM::IAssetLibrary*        assets,
        COM::IGraphicsDevice*      graphics,
        COM::ISimulation*          simulation,
        COM::Span<const std::byte> bytes,
        COM::StringView            virtualPath,
        const COM::ChainInNode*    options
    ) noexcept -> COM::Result<uint64_t, COM::AssetImportError> override {
        if (assets == nullptr || graphics == nullptr) {
            return COM::AssetImportError::InvalidArgument;
        }
        if (bytes.size > 0 && bytes.data == nullptr) {
            return COM::AssetImportError::InvalidArgument;
        }
        if (virtualPath.size == 0 || virtualPath.data == nullptr) {
            return COM::AssetImportError::InvalidArgument;
        }

        GLTF::ImportOptions importOpts {};
        GLTF::UploadOptions uploadOpts {};
        if (const auto parsed = ParseOptions(options, importOpts, uploadOpts); !parsed.HasValue()) {
            return ToImportError(parsed.Error());
        }

        const std::span<const uint8_t> rawBytes(
            reinterpret_cast<const uint8_t*>(bytes.data),
            bytes.size
        );
        const auto doc = GLTF::Decode(
            rawBytes,
            std::string_view(virtualPath.data, virtualPath.size),
            importOpts,
            files
        );
        if (!doc) {
            return ToImportError(doc.error());
        }
        const auto uploaded = GLTF::Upload(*assets, *graphics, simulation, *doc, uploadOpts);
        if (!uploaded) {
            return ToImportError(uploaded.error());
        }
        TrackTextures(*uploaded);
        return uploaded->hash;
    }

    auto LoadFromVirtualPath(
        COM::IAssetFileProvider* files,
        COM::IAssetLibrary*      assets,
        COM::IGraphicsDevice*    graphics,
        COM::ISimulation*        simulation,
        COM::StringView          virtualPath,
        const COM::ChainInNode*  options
    ) noexcept -> COM::Result<uint64_t, COM::AssetImportError> override {
        if (files == nullptr || assets == nullptr || graphics == nullptr) {
            return COM::AssetImportError::InvalidArgument;
        }
        if (virtualPath.size == 0 || virtualPath.data == nullptr) {
            return COM::AssetImportError::InvalidArgument;
        }

        GLTF::ImportOptions importOpts {};
        GLTF::UploadOptions uploadOpts {};
        if (const auto parsed = ParseOptions(options, importOpts, uploadOpts); !parsed.HasValue()) {
            return ToImportError(parsed.Error());
        }

        const auto doc = GLTF::Read(*files, std::string_view(virtualPath.data, virtualPath.size), importOpts);
        if (!doc) {
            return ToImportError(doc.error());
        }
        const auto uploaded = GLTF::Upload(*assets, *graphics, simulation, *doc, uploadOpts);
        if (!uploaded) {
            return ToImportError(uploaded.error());
        }
        TrackTextures(*uploaded);
        return uploaded->hash;
    }

    void UnloadTextures(COM::IGraphicsDevice* graphics) noexcept override {
        if (graphics != nullptr) {
            for (const TextureID tex: _ownedTextures) {
                graphics->UnloadTexture(tex);
            }
        }
        _ownedTextures.clear();
    }

  private:
    COM::Ref<COM::IAssetImporters> _importers {};

    static auto ParseOptions(
        const COM::ChainInNode* options,
        GLTF::ImportOptions&    importOpts,
        GLTF::UploadOptions&    uploadOpts
    ) noexcept -> COM::Result<void> {
        return COM::DispatchInChain<COM::AssetImportOptions, GLTF::ImportOptions>(
            options,
            [&]<typename T>(const T& value) noexcept {
                if constexpr (std::is_same_v<T, COM::AssetImportOptions>) {
                    uploadOpts.buildBLAS      = value.buildBLAS;
                    uploadOpts.buildColliders = value.buildColliders;
                } else if constexpr (std::is_same_v<T, GLTF::ImportOptions>) {
                    importOpts = value;
                }
            }
        );
    }

    void TrackTextures(const GLTF::Asset& asset) noexcept {
        if (!asset.ownsResources) {
            return;
        }
        for (const TextureID tex: asset.textures) {
            if (tex != TextureID {} &&
                std::find(_ownedTextures.begin(), _ownedTextures.end(), tex) == _ownedTextures.end()) {
                _ownedTextures.push_back(tex);
            }
        }
    }

    std::vector<TextureID> _ownedTextures {};
};

} // namespace

namespace ZHLN::COM {

ZHLN_EXPORT auto CreateAppLayerRaw(const ChainInNode* config) noexcept -> Result<IAppLayer*> {
    if (config != nullptr) {
        return config->data == nullptr ? Error::NullArgument : Error::UnsupportedExtension;
    }
    auto* instance = new (std::nothrow) GLTFPlugin();
    if (instance == nullptr) {
        return Error::AllocationFailed;
    }
    return static_cast<IAppLayer*>(instance);
}

} // namespace ZHLN::COM

template <>
ZHLN_EXPORT void ZHLN::COM::EntryPointWitness<&ZHLN::COM::CreateAppLayerRaw>::Seal() noexcept {}
