// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/COM/IAssetImporters.hpp
//
// The host's format-importer registry.
//
// It used to live in the engine: a plugin registered itself with
// IAssetLibrary::RegisterImporter in OnStart and any path-based prefab load went
// Engine -> importer -> back through the engine's VFS. Both halves of that are
// host policy -- which formats exist is decided by which plugin .so the host
// loaded, and how bytes are found is decided by which provider the host mounts
// -- so the registry moves to the host with them.
//
// Interface definition only. The concrete registry is supplied by the host
// environment: one host object is typically both this registry and the
// provider above it. It dispatches on the format token and hands the plugin
// the provider, the asset library (prefabs out) and the graphics device.

#include <Zahlen/COM/AssetImportError.hpp>
#include <Zahlen/COM/AssetTypes.hpp>
#include <Zahlen/COM/IAssetImporter.hpp>
#include <Zahlen/COM/Types.hpp>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Core/COM/Contract.hpp>
#include <Zahlen/Core/COM/IObject.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace ZHLN {

struct IAssetImporter;
struct IAssetLibrary;
struct IGraphicsDevice;
struct ISimulation;

struct IAssetImporters : COM::IObject {
    // A plugin registers its importer capability here in OnStart and takes it
    // back out in OnStop. The registry keeps its own reference.
    [[nodiscard]] virtual COM::Result<void, AssetImportError> Register(IAssetImporter* importer) noexcept = 0;
    virtual bool                       Unregister(IAssetImporter* importer) noexcept = 0;

    // True when some registered importer claims `formatOrPath` ("gltf", "a/b.glb").
    [[nodiscard]] virtual bool Has(COM::StringView formatOrPath) const noexcept = 0;

    // Opens `virtualPath` on the provider the host owns, dispatches to the
    // matching importer and returns the primary prefab ID it registered in
    // `assets`. `simulation` is forwarded for optional triangle-mesh collider
    // creation (may be null when colliders are disabled).
    [[nodiscard]] virtual COM::Result<PrefabID, AssetImportError> LoadFromVirtualPath(
        IAssetLibrary*     assets,
        IGraphicsDevice*   graphics,
        ISimulation*       simulation,
        COM::StringView         virtualPath,
        const COM::ChainInNode* options
    ) noexcept = 0;

    [[nodiscard]] virtual COM::Result<PrefabID, AssetImportError> LoadFromBytes(
        IAssetLibrary*        assets,
        IGraphicsDevice*      graphics,
        ISimulation*          simulation,
        COM::Span<const std::byte> bytes,
        COM::StringView            virtualPath,
        const COM::ChainInNode*    options
    ) noexcept = 0;

    // --- Ergonomics: compiled in the consumer's TU, never in the library ---

    [[nodiscard]] auto LoadFromVirtualPath(
        IAssetLibrary* assets, IGraphicsDevice* graphics, ISimulation* simulation, COM::StringView virtualPath
    ) noexcept -> COM::Result<PrefabID, AssetImportError> {
        return LoadFromVirtualPath(assets, graphics, simulation, virtualPath, nullptr);
    }

    [[nodiscard]] auto LoadFromBytes(
        IAssetLibrary* assets, IGraphicsDevice* graphics, ISimulation* simulation, COM::Span<const std::byte> bytes, COM::StringView virtualPath
    ) noexcept -> COM::Result<PrefabID, AssetImportError> {
        return LoadFromBytes(assets, graphics, simulation, bytes, virtualPath, nullptr);
    }

  protected:
    ~IAssetImporters() = default;
};

static_assert(COM::AuditInterfaceABI<IAssetImporters>(), "IAssetImporters violates the COM ABI rules.");

} // namespace ZHLN

namespace ZHLN::COM {

template <>
struct InterfaceContract<IAssetImporters> {
    [[nodiscard]] static consteval auto Hash() noexcept -> uint64_t {
        return CombinedContractHash<IAssetImporters, IAssetImporter, ISimulation>();
    }
};

} // namespace ZHLN::COM
