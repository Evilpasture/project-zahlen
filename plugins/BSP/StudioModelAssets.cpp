// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#include "StudioModelAssets.hpp"
#include "AssetUpload.hpp"
#include "StudioMaterial.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <optional>
#include <string>
#include <unordered_map>

namespace ZHLN::BSP {
namespace {

auto ValidPath(std::string_view path) -> bool {
    return !path.empty() && path.size() < 256 && path.find('\0') == std::string_view::npos;
}

auto RegisterStudioParts(IAssetLibrary& assets, std::string_view path,
                         std::span<const PrefabPartInfo> parts) -> COM::Result<PrefabID> {
    const std::array<PrefabNodeInfo, 1> nodes {{
        {.name = String64("root"), .parentIndex = -1, .localTransform = Mat4x4::Identity(), .hasMesh = false}
    }};
    return assets.RegisterPrefab(COM::InChain(PrefabRegistrationInfo {
        .virtualPath = path, .emissiveFactorScale = 1.0f, .nodes = nodes, .parts = parts
    }));
}

auto Placeholder(IAssetLibrary& assets, std::string_view path, bool colliders)
    -> std::expected<StudioAsset, Error> {
    if (!ValidPath(path)) return std::unexpected(Error::InvalidArgument);
    if (const PrefabID existing = assets.FindPrefab(path); existing.IsValid()) return StudioAsset {.id = existing};
    const auto key = std::string(path) + "#fallback";
    PrefabPartInfo part {.name = String64("placeholder"),
        .meshKey = assets.AssetHash(std::string_view(key)),
        .nodeIndex = 0, .boundingRadius = 0.433f,
        .localMin = {-0.25f, -0.25f, -0.25f}, .localMax = {0.25f, 0.25f, 0.25f},
        .boxCollider = colliders ? COM::Option<PrefabBoxCollider>(PrefabBoxCollider {.halfExtents = {0.25f, 0.25f, 0.25f}})
                                 : COM::Option<PrefabBoxCollider>(std::nullopt),
        .useBoxForMeshCollider = colliders};
    const auto registered = RegisterStudioParts(assets, path, std::span(&part, 1));
    if (!registered.HasValue()) return std::unexpected(AssetAuthoring::MapComError(registered.Error()));
    return StudioAsset {.id = registered.Value()};
}

} // namespace

auto UploadStudioAsset(IAssetLibrary& assets, IGraphicsDevice& graphics,
    const SourceVFS& vfs, const StudioModelData& data, std::string_view virtualPath,
    const StudioAssetOptions& options) -> std::expected<StudioAsset, Error> {
    if (!ValidPath(virtualPath)) return std::unexpected(Error::InvalidArgument);
    if (const PrefabID existing = assets.FindPrefab(virtualPath); existing.IsValid()) return StudioAsset {.id = existing};

    // Validate the complete CPU input before allocating any GPU resources.
    for (const auto& source: data.parts) {
        if (source.positions.empty() || source.indices.empty()) continue;
        if (source.positions.size() > UINT32_MAX || source.indices.size() > UINT32_MAX ||
            source.tangentFrames.size() != source.positions.size() || source.surfaces.size() != source.positions.size() ||
            source.indices.size() % 3 != 0) return std::unexpected(Error::InvalidArgument);
        for (const auto index: source.indices)
            if (index >= source.positions.size()) return std::unexpected(Error::InvalidArgument);
        if (!std::isfinite(source.boundsMin.x) || !std::isfinite(source.boundsMin.y) || !std::isfinite(source.boundsMin.z) ||
            !std::isfinite(source.boundsMax.x) || !std::isfinite(source.boundsMax.y) || !std::isfinite(source.boundsMax.z) ||
            source.boundsMin.x > source.boundsMax.x || source.boundsMin.y > source.boundsMax.y || source.boundsMin.z > source.boundsMax.z)
            return std::unexpected(Error::InvalidArgument);
    }

    AssetAuthoring::Upload                     upload {graphics};
    std::vector<PrefabPartInfo>           parts;
    std::unordered_map<std::string, TextureID> uploadedTextures;
    for (const auto& source: data.parts) {
        if (source.positions.empty() || source.indices.empty()) continue;
        auto streams        = MeshUpload::Streams::Indexed32(source.positions, source.indices, source.tangentFrames, source.surfaces);
        streams.buildBLAS   = options.buildBLAS;
        const auto uploaded = MeshUpload::Upload(graphics, streams);
        if (!uploaded.HasValue()) return std::unexpected(Error::UploadFailed);
        upload.meshes.push_back(uploaded.Value());

        std::optional<Error> textureError;
        const auto desc = StudioMaterial::Resolve(
            [&](std::string_view name, std::span<const std::byte> bytes, Extent2D extent, bool srgb) -> TextureID {
                if (textureError) return TextureID {};
                const auto key = std::string(name) + (srgb ? "#srgb" : "#linear");
                if (const auto it = uploadedTextures.find(key); it != uploadedTextures.end())
                    return it->second;
                const auto texture = graphics.CreateTexture(
                    extent, bytes, srgb ? TextureFormat::RGBA8_SRGB : TextureFormat::RGBA8_UNorm
                );
                if (!texture.HasValue()) { textureError = AssetAuthoring::MapComError(texture.Error()); return TextureID {}; }
                uploadedTextures.emplace(key, texture.Value());
                upload.textures.push_back(texture.Value());
                return texture.Value();
            }, vfs, source.materialName);
        if (textureError) return std::unexpected(*textureError);
        const auto material = desc.Create(graphics);
        if (!material.HasValue()) return std::unexpected(AssetAuthoring::MapComError(material.Error()));
        upload.materials.push_back(material.Value());

        const auto key = std::string(virtualPath) + "#part_" + std::to_string(parts.size());
        const FVec3 half {
            std::max(0.01f, (source.boundsMax.x - source.boundsMin.x) * 0.5f),
            std::max(0.01f, (source.boundsMax.y - source.boundsMin.y) * 0.5f),
            std::max(0.01f, (source.boundsMax.z - source.boundsMin.z) * 0.5f)
        };
        PrefabPartInfo part {.name = String64(source.materialName.c_str()),
            .meshKey = assets.AssetHash(std::string_view(key)), .materialAsset = material.Value(),
            .mesh = uploaded.Value(), .nodeIndex = 0,
            .boundingRadius = half.Length(),
            .localMin = {source.boundsMin.x, source.boundsMin.y, source.boundsMin.z},
            .localMax = {source.boundsMax.x, source.boundsMax.y, source.boundsMax.z},
            .boxCollider = options.import.buildColliders ? COM::Option<PrefabBoxCollider>(PrefabBoxCollider {.halfExtents = half})
                                                         : COM::Option<PrefabBoxCollider>(std::nullopt),
            .useBoxForMeshCollider = options.import.buildColliders};
        parts.push_back(part);
    }
    const auto registered = RegisterStudioParts(assets, virtualPath, parts);
    if (!registered.HasValue()) return std::unexpected(AssetAuthoring::MapComError(registered.Error()));
    upload.committed = true;
    // Registered materials retain every bound TextureID; drop the uploader's
    // initial creation refs immediately.
    for (const TextureID tex: upload.textures) {
        graphics.UnloadTexture(tex);
    }
    return StudioAsset {.id = registered.Value()};
}

auto LoadStudioAssetFromMemory(IAssetLibrary& assets, IGraphicsDevice& graphics,
    const SourceVFS& vfs, std::span<const std::byte> mdl, std::span<const std::byte> vvd,
    std::span<const std::byte> vtx, std::span<const std::byte> phy, std::string_view virtualPath,
    const StudioAssetOptions& options) -> std::expected<StudioAsset, Error> {
    if (!ValidPath(virtualPath)) return std::unexpected(Error::InvalidArgument);
    if (const PrefabID existing = assets.FindPrefab(virtualPath); existing.IsValid()) return StudioAsset {.id = existing};
    const auto parsed = ParseStudioModel(mdl, vvd, vtx, phy, options.import);
    if (!parsed) return Placeholder(assets, virtualPath, options.import.buildColliders);
    return UploadStudioAsset(assets, graphics, vfs, *parsed, virtualPath, options);
}

auto LoadStudioAsset(IAssetLibrary& assets, IGraphicsDevice& graphics,
    const SourceVFS& vfs, std::string_view virtualPath, const StudioAssetOptions& options)
    -> std::expected<StudioAsset, Error> {
    if (!ValidPath(virtualPath)) return std::unexpected(Error::InvalidArgument);
    if (const PrefabID existing = assets.FindPrefab(virtualPath); existing.IsValid()) return StudioAsset {.id = existing};
    const auto resolved = vfs.ResolveModel(virtualPath);
    if (!resolved) return Placeholder(assets, virtualPath, options.import.buildColliders);
    const auto mdl = vfs.ReadFile(*resolved);
    if (!mdl) return Placeholder(assets, virtualPath, options.import.buildColliders);
    auto base = *resolved;
    if (base.ends_with(".mdl")) base.resize(base.size() - 4);
    const auto vvd = vfs.ReadFile(base + ".vvd");
    const auto vtx = vfs.ReadFile(base + (vfs.Exists(base + ".dx90.vtx") ? ".dx90.vtx" : ".vtx"));
    const auto phy = vfs.ReadFile(base + ".phy");
    if (!vvd || !vtx) return Placeholder(assets, virtualPath, options.import.buildColliders);
    return LoadStudioAssetFromMemory(assets, graphics, vfs, *mdl, *vvd, *vtx,
        phy ? std::span<const std::byte>(*phy) : std::span<const std::byte> {}, virtualPath, options);
}
} // namespace ZHLN::BSP
