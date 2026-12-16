// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "GLTFDocument.hpp"
#include <Zahlen/COM/IAssetLibrary.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/COM/ISimulation.hpp>
namespace ZHLN::GLTF {
struct Asset {
    uint64_t hash        = 0;
    uint64_t gpuRevision = 0;
    // Only the successful initial uploader owns the replacement/texture lease.
    bool ownsResources = false;
    // Caller-owned textures; retire only after users are despawned and cache
    // cleared. Mesh ownership transfers to the cache. Cache hits own nothing.
    std::vector<TextureID> textures;
};
struct UploadOptions {
    bool buildBLAS      = true;
    bool buildColliders = true;
};
[[nodiscard]] auto Upload(
    IAssetLibrary&   assets,
    IGraphicsDevice& graphics,
    ISimulation*     simulation,
    const Document&       document,
    UploadOptions         options = {}
) -> std::expected<Asset, ImportError>;
// Explicitly refreshes a cached prefab's GPU resources between frames (not
// required for device-lost recovery, because GPU handles are virtualized by the
// renderer and survive device recreation automatically). The supplied Document
// must describe the original CPU prefab, not a hot reload. On failure asset and
// published resources are unchanged; on success the replaced textures are unloaded.
[[nodiscard]] auto
    RebuildGPUResources(IEngine& engine, const Document& document, Asset& asset, UploadOptions options = {}) -> std::expected<void, ImportError>;
} // namespace ZHLN::GLTF
