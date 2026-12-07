// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Binary-stable COM capability interface for dynamically loaded asset importer
// plugins (e.g. zahlen_plugin_gltf, zahlen_plugin_bsp). Format parsers and
// third-party decoders (cgltf, stb_image, simdjson, Source BSP/VTF/MDL) stay
// sealed inside the plugin .so while communicating with the host solely through
// IAssetFileProvider (bytes in), IAssetLibrary (prefabs out) and
// IGraphicsDevice (GPU upload).
//
// `files` is the host's own file provider, passed straight through: a plugin
// opens a virtual path on the provider that owns the mount, not on the engine.
// The engine is not in that path and does not keep a copy of the bytes.

#include <Zahlen/COM/AssetImportError.hpp>
#include <Zahlen/COM/IAssetFileProvider.hpp>
#include <Zahlen/COM/IAssetLibrary.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/COM/ISimulation.hpp>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Core/COM/IObject.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <Zahlen/Core/COM/Types.hpp>
#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace ZHLN {

// Generic import options accepted via COM::InChain by IAssetImporter plugins.
// Format-specific plugins may also accept their own POD chain nodes alongside
// this struct.
struct AssetImportOptions {
    bool buildBLAS      = true;
    bool buildColliders = true;
};

static_assert(std::is_standard_layout_v<AssetImportOptions> && std::is_trivially_copyable_v<AssetImportOptions>);

struct IAssetImporter : COM::IObject {
    // Short lowercase identifier for the format handled by this plugin
    // (e.g. "gltf", "bsp").
    [[nodiscard]] virtual COM::StringView FormatName() const noexcept = 0;

    // Decode raw format bytes, resolve any external dependencies through
    // `files`, upload GPU meshes/materials/textures through `graphics`, create
    // optional physics triangle-mesh colliders through `simulation` (may be
    // null when colliders are not requested), register the prefab(s) under
    // `virtualPath` in `assets`, and return the primary prefab hash. Optional
    // format/upload parameters arrive via `options` (a COM::ChainInNode chain).
    //
    // The answer is AssetImportError: "these bytes are not this format" and "the
    // device refused the texture" are different facts and both cross as
    // themselves. Nothing is logged on this path.
    [[nodiscard]] virtual COM::Result<uint64_t, AssetImportError> LoadFromBytes(
        IAssetFileProvider*   files,
        IAssetLibrary*        assets,
        IGraphicsDevice*      graphics,
        ISimulation*          simulation,
        COM::Span<const std::byte> bytes,
        COM::StringView            virtualPath,
        const COM::ChainInNode*    options
    ) noexcept = 0;

    // Read a format asset strictly from `virtualPath` (and any relative
    // dependencies) through `files`, upload GPU resources, create optional
    // collision shapes through `simulation` (may be null when colliders are
    // disabled), register the prefab(s) in `assets`, and return the primary
    // prefab hash. Importers never touch the OS filesystem directly, and never
    // query `graphics` for `ISimulation`.
    [[nodiscard]] virtual COM::Result<uint64_t, AssetImportError> LoadFromVirtualPath(
        IAssetFileProvider* files,
        IAssetLibrary*      assets,
        IGraphicsDevice*    graphics,
        ISimulation*        simulation,
        COM::StringView          virtualPath,
        const COM::ChainInNode*  options
    ) noexcept = 0;

    // Unload every TextureID created and owned by this importer instance. Call
    // only after despawning referencing entities and clearing cached prefabs.
    // Also invoked automatically from IAppLayer::OnStop when mounted in App.
    virtual void UnloadTextures(IGraphicsDevice* graphics) noexcept = 0;

    // --- Ergonomics: compiled in the consumer's TU, never in the library ---

    [[nodiscard]] auto LoadFromBytes(
        IAssetFileProvider*   files,
        IAssetLibrary*        assets,
        IGraphicsDevice*      graphics,
        ISimulation*          simulation,
        COM::Span<const std::byte> bytes,
        COM::StringView            virtualPath
    ) noexcept -> COM::Result<uint64_t, AssetImportError> {
        return LoadFromBytes(files, assets, graphics, simulation, bytes, virtualPath, nullptr);
    }

    [[nodiscard]] auto LoadFromVirtualPath(
        IAssetFileProvider* files,
        IAssetLibrary*      assets,
        IGraphicsDevice*    graphics,
        ISimulation*        simulation,
        COM::StringView          virtualPath
    ) noexcept -> COM::Result<uint64_t, AssetImportError> {
        return LoadFromVirtualPath(files, assets, graphics, simulation, virtualPath, nullptr);
    }

  protected:
    ~IAssetImporter() = default;
};

static_assert(COM::AuditInterfaceABI<IAssetImporter>(), "IAssetImporter violates the COM ABI rules.");

} // namespace ZHLN
