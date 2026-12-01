// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include <engine/AssetManager.hpp>
#include <render/RenderContext.hpp>
#include <Zahlen/Core/Hash.hpp>
#include <Zahlen/Threading/TaskSystem.hpp>
#include <bit>
#include <cmath>
#include <cstddef>
#include <limits>
#include <memory>
#include <utility>

namespace ZHLN {

namespace {

[[nodiscard]] constexpr auto CanonicalFloatBits(float v) noexcept -> uint32_t {
    return std::bit_cast<uint32_t>(v == 0.0f ? 0.0f : v);
}

} // namespace

auto HashProceduralMeshID(const ProceduralMeshRecipe& recipe) noexcept -> AssetID {
    std::size_t h = static_cast<std::size_t>(Hash64("ZHLN::ProceduralMesh::v1"));
    HashCombine(
        h,
        static_cast<std::size_t>(recipe.shape),
        static_cast<std::size_t>(CanonicalFloatBits(recipe.dimensions.x)),
        static_cast<std::size_t>(CanonicalFloatBits(recipe.dimensions.y)),
        static_cast<std::size_t>(CanonicalFloatBits(recipe.dimensions.z)),
        static_cast<std::size_t>(CanonicalFloatBits(recipe.color.x)),
        static_cast<std::size_t>(CanonicalFloatBits(recipe.color.y)),
        static_cast<std::size_t>(CanonicalFloatBits(recipe.color.z)),
        static_cast<std::size_t>(CanonicalFloatBits(recipe.color.w)),
        static_cast<std::size_t>(recipe.buildBLAS ? 1u : 0u)
    );
    const AssetID id {static_cast<uint64_t>(h)};
    return id ? id : AssetID {1};
}

auto HashProceduralMaterialID(const ProceduralMaterialRecipe& recipe) noexcept -> MaterialID {
    std::size_t h = static_cast<std::size_t>(Hash64("ZHLN::ProceduralMaterial::v1"));
    HashCombine(
        h,
        static_cast<std::size_t>(CanonicalFloatBits(recipe.color.x)),
        static_cast<std::size_t>(CanonicalFloatBits(recipe.color.y)),
        static_cast<std::size_t>(CanonicalFloatBits(recipe.color.z)),
        static_cast<std::size_t>(CanonicalFloatBits(recipe.color.w)),
        static_cast<std::size_t>(CanonicalFloatBits(recipe.roughness)),
        static_cast<std::size_t>(CanonicalFloatBits(recipe.metallic))
    );
    const MaterialID id {static_cast<uint64_t>(h)};
    return id ? id : MaterialID {1};
}

auto HashMaterialOverrideID(const Material& mat) noexcept -> MaterialID {
    std::size_t h = static_cast<std::size_t>(Hash64("ZHLN::MaterialOverride::v1"));
    HashCombine(
        h,
        static_cast<std::size_t>(mat.pipeline.raw),
        static_cast<std::size_t>(mat.prePassPipeline.raw),
        static_cast<std::size_t>(mat.albedoMap.raw),
        static_cast<std::size_t>(mat.normalMap.raw),
        static_cast<std::size_t>(mat.pbrMap.raw),
        static_cast<std::size_t>(mat.emissiveMap.raw),
        static_cast<std::size_t>(mat.bakedIrradianceMap.raw),
        static_cast<std::size_t>(CanonicalFloatBits(mat.bakedIrradianceScale)),
        static_cast<std::size_t>(CanonicalFloatBits(mat.baseColorFactor.x)),
        static_cast<std::size_t>(CanonicalFloatBits(mat.baseColorFactor.y)),
        static_cast<std::size_t>(CanonicalFloatBits(mat.baseColorFactor.z)),
        static_cast<std::size_t>(CanonicalFloatBits(mat.baseColorFactor.w)),
        static_cast<std::size_t>(CanonicalFloatBits(mat.emissiveFactor.x)),
        static_cast<std::size_t>(CanonicalFloatBits(mat.emissiveFactor.y)),
        static_cast<std::size_t>(CanonicalFloatBits(mat.emissiveFactor.z)),
        static_cast<std::size_t>(CanonicalFloatBits(mat.emissiveFactor.w)),
        static_cast<std::size_t>(CanonicalFloatBits(mat.metallicFactor)),
        static_cast<std::size_t>(CanonicalFloatBits(mat.roughnessFactor)),
        static_cast<std::size_t>(CanonicalFloatBits(mat.alphaCutoff)),
        static_cast<std::size_t>(mat.alphaMode),
        static_cast<std::size_t>(mat.doubleSided ? 1u : 0u),
        static_cast<std::size_t>(mat.unlit ? 1u : 0u),
        static_cast<std::size_t>(CanonicalFloatBits(mat.transmissionFactor)),
        static_cast<std::size_t>(mat.transmissionMap.raw),
        static_cast<std::size_t>(CanonicalFloatBits(mat.iridescenceFactor)),
        static_cast<std::size_t>(CanonicalFloatBits(mat.filmThicknessNm)),
        static_cast<std::size_t>(CanonicalFloatBits(mat.filmThicknessMinNm)),
        static_cast<std::size_t>(CanonicalFloatBits(mat.volumeThicknessM)),
        static_cast<std::size_t>(CanonicalFloatBits(mat.ior)),
        static_cast<std::size_t>(CanonicalFloatBits(mat.normalScale)),
        static_cast<std::size_t>(mat.filmThicknessMap.raw),
        static_cast<std::size_t>(mat.iridescenceMap.raw),
        static_cast<std::size_t>(mat.volumeThicknessMap.raw),
        static_cast<std::size_t>(CanonicalFloatBits(mat.clearcoatFactor)),
        static_cast<std::size_t>(CanonicalFloatBits(mat.clearcoatRoughnessFactor)),
        static_cast<std::size_t>(CanonicalFloatBits(mat.clearcoatNormalScale)),
        static_cast<std::size_t>(mat.clearcoatMap.raw),
        static_cast<std::size_t>(mat.clearcoatRoughnessMap.raw),
        static_cast<std::size_t>(mat.clearcoatNormalMap.raw),
        static_cast<std::size_t>(CanonicalFloatBits(mat.anisotropyStrength)),
        static_cast<std::size_t>(CanonicalFloatBits(mat.anisotropyRotation)),
        static_cast<std::size_t>(mat.anisotropyMap.raw),
        static_cast<std::size_t>(CanonicalFloatBits(mat.sheenColorFactor.x)),
        static_cast<std::size_t>(CanonicalFloatBits(mat.sheenColorFactor.y)),
        static_cast<std::size_t>(CanonicalFloatBits(mat.sheenColorFactor.z)),
        static_cast<std::size_t>(CanonicalFloatBits(mat.sheenRoughnessFactor)),
        static_cast<std::size_t>(mat.sheenColorMap.raw),
        static_cast<std::size_t>(mat.sheenRoughnessMap.raw),
        static_cast<std::size_t>(mat.occlusionMap.raw),
        static_cast<std::size_t>(CanonicalFloatBits(mat.occlusionStrength)),
        static_cast<std::size_t>(mat.specularEnabled ? 1u : 0u),
        static_cast<std::size_t>(mat.environmentReflectionEnabled ? 1u : 0u),
        static_cast<std::size_t>(mat.environmentReflectionAlphaMask ? 1u : 0u),
        static_cast<std::size_t>(CanonicalFloatBits(mat.environmentReflectionFactor)),
        static_cast<std::size_t>(CanonicalFloatBits(mat.specularFactor)),
        static_cast<std::size_t>(CanonicalFloatBits(mat.specularColorFactor.x)),
        static_cast<std::size_t>(CanonicalFloatBits(mat.specularColorFactor.y)),
        static_cast<std::size_t>(CanonicalFloatBits(mat.specularColorFactor.z)),
        static_cast<std::size_t>(mat.specularMap.raw),
        static_cast<std::size_t>(mat.specularTexMode)
    );
    for (const auto& sampler: mat.textureSamplers) {
        HashCombine(h, static_cast<std::size_t>(sampler.s), static_cast<std::size_t>(sampler.t));
    }
    for (const auto& xform: mat.textureTransforms) {
        HashCombine(
            h,
            static_cast<std::size_t>(CanonicalFloatBits(xform.offset.x)),
            static_cast<std::size_t>(CanonicalFloatBits(xform.offset.y)),
            static_cast<std::size_t>(CanonicalFloatBits(xform.scale.x)),
            static_cast<std::size_t>(CanonicalFloatBits(xform.scale.y)),
            static_cast<std::size_t>(CanonicalFloatBits(xform.rotation)),
            static_cast<std::size_t>(xform.texCoord)
        );
    }
    const MaterialID id {static_cast<uint64_t>(h)};
    return id ? id : MaterialID {1};
}

auto HashMaterialBuildDescID(const MaterialBuildDesc& desc) noexcept -> MaterialID {
    std::size_t h = static_cast<std::size_t>(Hash64("ZHLN::MaterialBuildDesc::v1"));
    HashCombine(
        h,
        static_cast<std::size_t>(desc.doubleSided ? 1u : 0u),
        static_cast<std::size_t>(desc.unlit ? 1u : 0u),
        static_cast<std::size_t>(desc.alphaBlend ? 1u : 0u),
        static_cast<std::size_t>(desc.additiveBlend ? 1u : 0u),
        static_cast<std::size_t>(desc.alphaMode),
        static_cast<std::size_t>(CanonicalFloatBits(desc.alphaCutoff)),
        static_cast<std::size_t>(CanonicalFloatBits(desc.metallic)),
        static_cast<std::size_t>(CanonicalFloatBits(desc.roughness)),
        static_cast<std::size_t>(CanonicalFloatBits(desc.baseColor.x)),
        static_cast<std::size_t>(CanonicalFloatBits(desc.baseColor.y)),
        static_cast<std::size_t>(CanonicalFloatBits(desc.baseColor.z)),
        static_cast<std::size_t>(CanonicalFloatBits(desc.baseColor.w)),
        static_cast<std::size_t>(CanonicalFloatBits(desc.emissive.x)),
        static_cast<std::size_t>(CanonicalFloatBits(desc.emissive.y)),
        static_cast<std::size_t>(CanonicalFloatBits(desc.emissive.z)),
        static_cast<std::size_t>(CanonicalFloatBits(desc.emissive.w)),
        static_cast<std::size_t>(CanonicalFloatBits(desc.transmissionFactor)),
        static_cast<std::size_t>(desc.transmissionMap.raw),
        static_cast<std::size_t>(CanonicalFloatBits(desc.iridescenceFactor)),
        static_cast<std::size_t>(CanonicalFloatBits(desc.filmThicknessNm)),
        static_cast<std::size_t>(CanonicalFloatBits(desc.filmThicknessMinNm)),
        static_cast<std::size_t>(CanonicalFloatBits(desc.volumeThicknessM)),
        static_cast<std::size_t>(CanonicalFloatBits(desc.ior)),
        static_cast<std::size_t>(CanonicalFloatBits(desc.normalScale)),
        static_cast<std::size_t>(desc.albedoMap.raw),
        static_cast<std::size_t>(desc.normalMap.raw),
        static_cast<std::size_t>(desc.pbrMap.raw),
        static_cast<std::size_t>(desc.emissiveMap.raw),
        static_cast<std::size_t>(desc.bakedIrradianceMap.raw),
        static_cast<std::size_t>(CanonicalFloatBits(desc.bakedIrradianceScale)),
        static_cast<std::size_t>(desc.filmThicknessMap.raw),
        static_cast<std::size_t>(desc.iridescenceMap.raw),
        static_cast<std::size_t>(desc.volumeThicknessMap.raw),
        static_cast<std::size_t>(CanonicalFloatBits(desc.clearcoatFactor)),
        static_cast<std::size_t>(CanonicalFloatBits(desc.clearcoatRoughnessFactor)),
        static_cast<std::size_t>(CanonicalFloatBits(desc.clearcoatNormalScale)),
        static_cast<std::size_t>(desc.clearcoatMap.raw),
        static_cast<std::size_t>(desc.clearcoatRoughnessMap.raw),
        static_cast<std::size_t>(desc.clearcoatNormalMap.raw),
        static_cast<std::size_t>(CanonicalFloatBits(desc.anisotropyStrength)),
        static_cast<std::size_t>(CanonicalFloatBits(desc.anisotropyRotation)),
        static_cast<std::size_t>(desc.anisotropyMap.raw),
        static_cast<std::size_t>(CanonicalFloatBits(desc.sheenColorFactor.x)),
        static_cast<std::size_t>(CanonicalFloatBits(desc.sheenColorFactor.y)),
        static_cast<std::size_t>(CanonicalFloatBits(desc.sheenColorFactor.z)),
        static_cast<std::size_t>(CanonicalFloatBits(desc.sheenRoughnessFactor)),
        static_cast<std::size_t>(desc.sheenColorMap.raw),
        static_cast<std::size_t>(desc.sheenRoughnessMap.raw),
        static_cast<std::size_t>(desc.occlusionMap.raw),
        static_cast<std::size_t>(CanonicalFloatBits(desc.occlusionStrength)),
        static_cast<std::size_t>(desc.specularEnabled ? 1u : 0u),
        static_cast<std::size_t>(desc.environmentReflectionEnabled ? 1u : 0u),
        static_cast<std::size_t>(desc.environmentReflectionAlphaMask ? 1u : 0u),
        static_cast<std::size_t>(CanonicalFloatBits(desc.environmentReflectionFactor)),
        static_cast<std::size_t>(CanonicalFloatBits(desc.specularFactor)),
        static_cast<std::size_t>(CanonicalFloatBits(desc.specularColorFactor.x)),
        static_cast<std::size_t>(CanonicalFloatBits(desc.specularColorFactor.y)),
        static_cast<std::size_t>(CanonicalFloatBits(desc.specularColorFactor.z)),
        static_cast<std::size_t>(desc.specularMap.raw),
        static_cast<std::size_t>(desc.specularTexMode)
    );
    for (const auto& sampler: desc.textureSamplers) {
        HashCombine(h, static_cast<std::size_t>(sampler.s), static_cast<std::size_t>(sampler.t));
    }
    for (const auto& xform: desc.textureTransforms) {
        HashCombine(
            h,
            static_cast<std::size_t>(CanonicalFloatBits(xform.offset.x)),
            static_cast<std::size_t>(CanonicalFloatBits(xform.offset.y)),
            static_cast<std::size_t>(CanonicalFloatBits(xform.scale.x)),
            static_cast<std::size_t>(CanonicalFloatBits(xform.scale.y)),
            static_cast<std::size_t>(CanonicalFloatBits(xform.rotation)),
            static_cast<std::size_t>(xform.texCoord)
        );
    }
    const MaterialID id {static_cast<uint64_t>(h)};
    return id ? id : MaterialID {1};
}

AssetManager::~AssetManager() {
    ClearCache();
}

auto AssetManager::MountPak(std::string_view pakFilePath) -> std::expected<void, ErrorCode> {
    if (_fileSource == nullptr) {
        return std::unexpected(AssetFileError::ProviderMissing);
    }
    return _fileSource->MountPak(pakFilePath);
}

auto AssetManager::MountDirectory(std::string_view directory, std::string_view virtualPrefix, bool caseInsensitive) -> std::expected<void, ErrorCode> {
    if (_fileSource == nullptr) {
        return std::unexpected(AssetFileError::ProviderMissing);
    }
    return _fileSource->MountDirectory(directory, virtualPrefix, caseInsensitive);
}

auto AssetManager::UnmountDirectory(std::string_view directory) -> std::expected<void, ErrorCode> {
    if (_fileSource == nullptr) {
        return std::unexpected(AssetFileError::ProviderMissing);
    }
    return _fileSource->UnmountDirectory(directory);
}

auto AssetManager::VirtualFileExists(std::string_view virtualPath) const noexcept -> bool {
    return _fileSource != nullptr && _fileSource->Exists(virtualPath);
}

auto AssetManager::VirtualFileSize(std::string_view virtualPath) const -> std::expected<uint64_t, ErrorCode> {
    if (_fileSource == nullptr) {
        return std::unexpected(AssetFileError::ProviderMissing);
    }
    return _fileSource->FileSize(virtualPath);
}

auto AssetManager::OpenVirtualFile(std::string_view virtualPath) const -> std::expected<AssetFilePin, ErrorCode> {
    if (_fileSource == nullptr) {
        return std::unexpected(AssetFileError::ProviderMissing);
    }
    AssetFileView view {};
    const auto    opened = _fileSource->Open(virtualPath, view);
    if (!opened) {
        return std::unexpected(opened.error());
    }
    return AssetFilePin(_fileSource, view);
}

auto AssetManager::GetCachedPrefab(uint64_t hash) -> ZHLN::Optional<ModelPrefab&> {
    ModelPrefab* found = BorrowCachedPrefab(hash);
    return found != nullptr ? ZHLN::Optional<ModelPrefab&> {*found} : ZHLN::Optional<ModelPrefab&> {std::nullopt};
}

auto AssetManager::GetCachedPrefab(uint64_t hash) const noexcept -> ZHLN::Optional<const ModelPrefab&> {
    const ModelPrefab* found = BorrowCachedPrefab(hash);
    return found != nullptr ? ZHLN::Optional<const ModelPrefab&> {*found} : ZHLN::Optional<const ModelPrefab&> {std::nullopt};
}

auto AssetManager::BorrowCachedPrefab(uint64_t hash) const noexcept -> ModelPrefab* {
    ModelPrefab* found = nullptr;
    _prefabCache.With(hash, [&](ModelPrefab& prefab) { found = &prefab; });
    return found;
}

void AssetManager::CachePrefab(uint64_t hash, ModelPrefab* prefab) {
    _prefabCache.Insert(hash, prefab);
}

void AssetManager::CachePrefab(uint64_t hash, std::unique_ptr<ModelPrefab> prefab) {
    _prefabCache.Insert(hash, std::move(prefab));
}

void AssetManager::UseRenderContext(RenderContext& ctx) noexcept {
    if (_renderContext != nullptr && _renderContext != &ctx) {
        ReleaseCachedMeshBuffers();
    }
    _renderContext = &ctx;
}

void AssetManager::ReleaseCachedMeshBuffers() noexcept {
    if (_renderContext == nullptr) {
        return;
    }
    // First drop every alias, then retire buffers. Several ModelParts can
    // reference the same compiled glTF primitive; DestroyMesh is idempotent
    // for duplicate generational IDs.
    _prefabCache.ForEach([this](ModelPrefab& prefab) {
        for (const auto& part: prefab.parts) {
            if (part.meshAsset != AssetID {}) {
                _renderContext->UnregisterGPUMesh(part.meshAsset);
            }
        }
    });
    _prefabCache.ForEach([this](ModelPrefab& prefab) {
        for (auto& part: prefab.parts) {
            if (part.meshHandle != MeshID {}) {
                _renderContext->DestroyMeshID(part.meshHandle);
                part.meshHandle = {};
            } else if (part.mesh.posBuffer != BufferID {}) {
                _renderContext->DestroyMesh(part.mesh);
            }
            part.mesh = {};
        }
    });
    {
        ZHLN::MutexGuard guard(_proceduralMutex);
        for (auto& [id, entry]: _proceduralMeshes) {
            if (id != AssetID {}) {
                _renderContext->UnregisterGPUMesh(id);
            }
            if (entry.meshHandle != MeshID {}) {
                _renderContext->DestroyMeshID(entry.meshHandle);
                entry.meshHandle = {};
                entry.mesh       = {};
            } else if (entry.mesh.posBuffer != BufferID {}) {
                _renderContext->DestroyMesh(entry.mesh);
                entry.mesh = {};
            }
        }
        for (auto& [id, entry]: _proceduralMaterials) {
            if (id != MaterialID {}) {
                _renderContext->UnregisterGPUMaterial(id);
            }
            entry.material.pipeline        = PipelineID {};
            entry.material.prePassPipeline = PipelineID {};
        }
    }
}

void AssetManager::InvalidateGPUMeshes() noexcept {
    // The old RenderContext's buffer pool is being destroyed. Do not pass its
    // IDs to the replacement renderer even if it reuses the same slots.
    _prefabCache.ForEach([](ModelPrefab& prefab) {
        prefab.gpuResourcesReady = false;
        for (auto& part: prefab.parts) {
            part.mesh                            = {};
            part.meshHandle                      = {};
            part.defaultMaterial.pipeline        = PipelineID {};
            part.defaultMaterial.prePassPipeline = PipelineID {};
        }
    });
    {
        ZHLN::MutexGuard guard(_proceduralMutex);
        for (auto& [id, entry]: _proceduralMeshes) {
            (void)id;
            entry.mesh       = {};
            entry.meshHandle = {};
        }
        for (auto& [id, entry]: _proceduralMaterials) {
            (void)id;
            entry.material.pipeline        = PipelineID {};
            entry.material.prePassPipeline = PipelineID {};
        }
    }
    _renderContext = nullptr;
}

auto AssetManager::FindProceduralMesh(AssetID id) const noexcept -> std::optional<Mesh> {
    if (id == AssetID {}) {
        return std::nullopt;
    }
    ZHLN::MutexGuard guard(_proceduralMutex);
    const auto       it = _proceduralMeshes.find(id);
    if (it == _proceduralMeshes.end() || it->second.mesh.posBuffer == BufferID {}) {
        return std::nullopt;
    }
    return it->second.mesh;
}

auto AssetManager::FindProceduralMeshHandle(AssetID id) const noexcept -> MeshID {
    if (id == AssetID {}) {
        return {};
    }
    ZHLN::MutexGuard guard(_proceduralMutex);
    const auto       it = _proceduralMeshes.find(id);
    if (it == _proceduralMeshes.end()) {
        return {};
    }
    return it->second.meshHandle;
}

void AssetManager::CacheProceduralMesh(AssetID id, const ProceduralMeshRecipe& recipe, const Mesh& mesh, MeshID meshHandle) {
    if (id == AssetID {}) {
        return;
    }
    Mesh   replaced {};
    MeshID replacedHandle {};
    {
        ZHLN::MutexGuard guard(_proceduralMutex);
        auto&            entry = _proceduralMeshes[id];
        if (entry.meshHandle != MeshID {} && entry.meshHandle != meshHandle) {
            replacedHandle = entry.meshHandle;
        } else if (entry.mesh.posBuffer != BufferID {} && entry.mesh.posBuffer != mesh.posBuffer) {
            replaced = entry.mesh;
        }
        entry.recipe     = recipe;
        entry.mesh       = mesh;
        entry.meshHandle = meshHandle;
    }
    if (_renderContext != nullptr) {
        if (replacedHandle != MeshID {}) {
            _renderContext->DestroyMeshID(replacedHandle);
        } else if (replaced.posBuffer != BufferID {}) {
            _renderContext->DestroyMesh(replaced);
        }
    }
}

auto AssetManager::FindProceduralMaterial(MaterialID id) const noexcept -> std::optional<Material> {
    if (id == MaterialID {}) {
        return std::nullopt;
    }
    ZHLN::MutexGuard guard(_proceduralMutex);
    const auto       it = _proceduralMaterials.find(id);
    if (it == _proceduralMaterials.end() || it->second.material.pipeline == PipelineID {}) {
        return std::nullopt;
    }
    return it->second.material;
}

void AssetManager::CacheProceduralMaterial(MaterialID id, const ProceduralMaterialRecipe& recipe, const Material& material) {
    if (id == MaterialID {}) {
        return;
    }
    ZHLN::MutexGuard guard(_proceduralMutex);
    auto&            entry = _proceduralMaterials[id];
    entry.recipe           = recipe;
    entry.material         = material;
}

auto AssetManager::CopyProceduralMeshRecipes() const -> std::vector<std::pair<AssetID, ProceduralMeshRecipe>> {
    ZHLN::MutexGuard guard(_proceduralMutex);
    std::vector<std::pair<AssetID, ProceduralMeshRecipe>> out;
    out.reserve(_proceduralMeshes.size());
    for (const auto& [id, entry]: _proceduralMeshes) {
        out.emplace_back(id, entry.recipe);
    }
    return out;
}

auto AssetManager::CopyProceduralMaterialRecipes() const -> std::vector<std::pair<MaterialID, ProceduralMaterialRecipe>> {
    ZHLN::MutexGuard guard(_proceduralMutex);
    std::vector<std::pair<MaterialID, ProceduralMaterialRecipe>> out;
    out.reserve(_proceduralMaterials.size());
    for (const auto& [id, entry]: _proceduralMaterials) {
        out.emplace_back(id, entry.recipe);
    }
    return out;
}

auto AssetManager::CacheCollisionMesh(CollisionAssetID id, Physics::MeshGeometry geometry) -> bool {
    if (id == CollisionAssetID {} || geometry.vertices.size() < 3 || geometry.indices.size() < 3 ||
        geometry.indices.size() % 3 != 0 || geometry.vertices.size() > UINT32_MAX || geometry.indices.size() > UINT32_MAX) return false;
    for (const auto& v: geometry.vertices) {
        if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z)) return false;
    }
    bool anyTriangle = false;
    for (size_t i = 0; i < geometry.indices.size(); i += 3) {
        const auto a = geometry.indices[i], b = geometry.indices[i + 1], c = geometry.indices[i + 2];
        if (a >= geometry.vertices.size() || b >= geometry.vertices.size() || c >= geometry.vertices.size()) return false;
        anyTriangle |= a != b && b != c && a != c;
    }
    if (!anyTriangle) return false;
    auto snapshot = std::make_shared<const Physics::MeshGeometry>(std::move(geometry));
    ZHLN::MutexGuard guard(_collisionMutex);
    const auto rawID = id.raw;
    if (!_collisionMeshes.With(rawID, [&](auto& current) { current = snapshot; })) {
        _collisionMeshes.Insert(rawID, std::make_unique<std::shared_ptr<const Physics::MeshGeometry>>(std::move(snapshot)));
    }
    return true;
}

auto AssetManager::FindCollisionMesh(CollisionAssetID id) const noexcept -> std::shared_ptr<const Physics::MeshGeometry> {
    if (!id) return {};
    return _collisionMeshes.With(id.raw, [](const auto& current) { return current; }).value_or(nullptr);
}

void AssetManager::ClearCache() noexcept {
    {
        ZHLN::MutexGuard guard(_collisionMutex);
        _collisionMeshes.Clear();
    }
    ReleaseCachedMeshBuffers();
    {
        ZHLN::MutexGuard guard(_proceduralMutex);
        _proceduralMeshes.clear();
        _proceduralMaterials.clear();
    }
    _prefabCache.Clear();
    _environmentImages.Clear();
}

uint32_t AssetManager::GetCachedPrefabs(ModelPrefab** outPrefabs, uint32_t maxCount) {
    return _prefabCache.GetAll(outPrefabs, maxCount);
}

auto AssetManager::CacheEnvironmentImage(std::string_view key, EnvironmentImage image) -> bool {
    if (key.empty() || image.width == 0 || image.height == 0 || static_cast<size_t>(image.width) > std::numeric_limits<size_t>::max() / 4u / image.height ||
        image.rgba.size() != static_cast<size_t>(image.width) * image.height * 4u ||
        (!image.lightingRgba.empty() && image.lightingRgba.size() != image.rgba.size()) || (image.sun.has_value() && image.lightingRgba.empty())) {
        return false;
    }
    if (image.sun) {
        float directionLength = 0.0f;
        for (int c = 0; c < 3; ++c) {
            const float dir      = image.sun->direction[c];
            const float strength = image.sun->irradiance[c];
            if (!std::isfinite(dir) || !std::isfinite(strength) || strength < 0.0f) {
                return false;
            }
            directionLength += dir * dir;
        }
        if (!std::isfinite(directionLength) || std::abs(directionLength - 1.0f) > 0.01f) {
            return false;
        }
        for (const auto& coeff: image.sun->diffuseSH) {
            for (float channel: coeff) {
                if (!std::isfinite(channel)) {
                    return false;
                }
            }
        }
    }
    _environmentImages.Insert(HashAssetPath(key), std::make_unique<EnvironmentImage>(std::move(image)));
    return true;
}

auto AssetManager::FindEnvironmentImage(std::string_view key) const noexcept -> std::optional<EnvironmentImageView> {
    if (key.empty()) {
        return std::nullopt;
    }
    // The lock is held while the view is built, so the spans it carries stay
    // valid until the caller's next ClearCache (the documented contract).
    // With() returns the value snapshot directly; no out-parameter needed.
    return _environmentImages.With(HashAssetPath(key), [](const EnvironmentImage& image) {
        return EnvironmentImageView {
            .rgba         = image.rgba,
            .lightingRgba = image.lightingRgba,
            .sun          = image.sun,
            .width        = image.width,
            .height       = image.height,
            .contentHash  = image.contentHash,
        };
    });
}

} // namespace ZHLN
