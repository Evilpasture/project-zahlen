// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

// Dynamically loadable COM::IAppLayer + COM::IAssetImporter plugin for glTF 2.0
// (.gltf / .glb). Isolates cgltf, stb_image (zahlen_image), and simdjson
// (zahlen_serialization) behind the COM plugin boundary so hosts can import
// glTF assets without linking third-party format libraries.

#include <glTF/GLTFAssets.hpp>

#include <Zahlen/COM/IAssetImporter.hpp>
#include <Zahlen/COM/IAssetImporters.hpp>
#include <Zahlen/COM/PluginServices.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IPlugin.hpp>
#include <Zahlen/Common.h>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Core/COM/Contract.hpp>
#include <algorithm>
#include <new>
#include <span>
#include <string_view>
#include <type_traits>
#include <vector>

namespace {

using namespace ZHLN;

class GLTFPlugin final : public COM::Implements<GLTFPlugin, COM::IAppLayer, COM::IAssetImporter> {
  public:
    explicit GLTFPlugin(COM::PluginServices services) noexcept: _services(services) {
    }

    // --- COM::IAppLayer ------------------------------------------------------

    auto OnStart(COM::IEngine* engine) noexcept -> COM::Result<void> override {
        // The host's registry is where dispatch lives now. The engine registry
        // is still fed so nothing that uses it changes until it is deleted.
        if (_services.importers != nullptr) {
            if (const auto reg = _services.importers->Register(static_cast<COM::IAssetImporter*>(this)); !reg.HasValue()) {
                return reg.error;
            }
        }
        if (engine != nullptr && engine->Assets() != nullptr) {
            if (const auto reg = engine->Assets()->RegisterImporter(static_cast<COM::IAssetImporter*>(this));
                !reg.HasValue()) {
                return reg.error;
            }
        }
        return {};
    }

    auto OnTick(COM::IEngine*, float) noexcept -> COM::Result<void> override {
        return {};
    }

    auto OnBeforeRender(COM::IEngine*, float) noexcept -> COM::Result<void> override {
        return {};
    }

    auto OnAfterTick(COM::IEngine*, float) noexcept -> COM::Result<void> override {
        return {};
    }

    void OnStop(COM::IEngine* engine) noexcept override {
        if (_services.importers != nullptr) {
            (void)_services.importers->Unregister(static_cast<COM::IAssetImporter*>(this));
        }
        if (engine != nullptr) {
            if (engine->Assets() != nullptr) {
                (void)engine->Assets()->UnregisterImporter(static_cast<COM::IAssetImporter*>(this));
            }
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
        COM::Span<const std::byte> bytes,
        COM::StringView            virtualPath,
        const COM::ChainInNode*    options
    ) noexcept -> COM::Result<uint64_t> override {
        if (assets == nullptr || graphics == nullptr) {
            return COM::Error::NullArgument;
        }
        if (bytes.size > 0 && bytes.data == nullptr) {
            return COM::Error::NullArgument;
        }
        if (virtualPath.size == 0 || virtualPath.data == nullptr) {
            return COM::Error::InvalidArgument;
        }

        GLTF::ImportOptions importOpts {};
        GLTF::UploadOptions uploadOpts {};
        if (const auto parsed = ParseOptions(options, importOpts, uploadOpts); !parsed.HasValue()) {
            return parsed.error;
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
            return doc.error();
        }
        const auto uploaded = GLTF::Upload(*assets, *graphics, *doc, uploadOpts);
        if (!uploaded) {
            return uploaded.error();
        }
        TrackTextures(*uploaded);
        return uploaded->hash;
    }

    auto LoadFromVirtualPath(
        COM::IAssetFileProvider* files,
        COM::IAssetLibrary*      assets,
        COM::IGraphicsDevice*    graphics,
        COM::StringView          virtualPath,
        const COM::ChainInNode*  options
    ) noexcept -> COM::Result<uint64_t> override {
        if (files == nullptr || assets == nullptr || graphics == nullptr) {
            return COM::Error::NullArgument;
        }
        if (virtualPath.size == 0 || virtualPath.data == nullptr) {
            return COM::Error::InvalidArgument;
        }

        GLTF::ImportOptions importOpts {};
        GLTF::UploadOptions uploadOpts {};
        if (const auto parsed = ParseOptions(options, importOpts, uploadOpts); !parsed.HasValue()) {
            return parsed.error;
        }

        const auto doc = GLTF::Read(*files, std::string_view(virtualPath.data, virtualPath.size), importOpts);
        if (!doc) {
            return doc.error();
        }
        const auto uploaded = GLTF::Upload(*assets, *graphics, *doc, uploadOpts);
        if (!uploaded) {
            return uploaded.error();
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
    COM::PluginServices _services {};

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
    PluginServices services {};
    const auto     checked = DispatchInChain<PluginServices>(
        config,
        [&]<typename T>(const T& value) noexcept {
            if constexpr (std::is_same_v<T, PluginServices>) {
                services = value;
            }
        });
    if (!checked.HasValue()) {
        return checked.error;
    }
    auto* instance = new (std::nothrow) GLTFPlugin(services);
    if (instance == nullptr) {
        return Error::AllocationFailed;
    }
    return static_cast<IAppLayer*>(instance);
}

} // namespace ZHLN::COM

template <>
ZHLN_EXPORT void ZHLN::COM::EntryPointWitness<&ZHLN::COM::CreateAppLayerRaw>::Seal() noexcept {}
