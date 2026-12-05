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

auto HashMaterialBuildDescID(const Renderer::MaterialBuildDesc& desc) noexcept -> MaterialID {
    // A stable identity seed, not a namespace path: the type moved to
    // ZHLN::Renderer and this string deliberately did not move with it, so
    // MaterialIDs derived from a build desc stay what they were.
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

void AssetManager::UseRenderContext(Renderer::RenderContext& ctx) noexcept {
    if (_renderContext != nullptr && _renderContext != &ctx) {
        ReleaseCachedMeshBuffers();
    }
    _renderContext = &ctx;
}

void AssetManager::ReleaseCachedMeshBuffers() noexcept {
    if (_renderContext == nullptr) {
        return;
    }
    // Retire the buffers the parts hold. DestroyBuffer is idempotent for a
    // generational ID, so two parts sharing a primitive is not a double free.
    _prefabCache.ForEach([this](ModelPrefab& prefab) {
        for (auto& part: prefab.parts) {
            for (const BufferID buffer: {part.mesh.positions, part.mesh.tangentFrames, part.mesh.surfaces, part.mesh.skin,
                                         part.mesh.indices, part.mesh.meshlets, part.mesh.meshletVertices, part.mesh.meshletTriangles}) {
                _renderContext->DestroyBuffer(buffer);
            }
            part.mesh = {};
        }
    });
}

void AssetManager::InvalidateGPUMeshes() noexcept {
    // The old RenderContext's buffer pool is being destroyed. Do not pass its
    // IDs to the replacement renderer even if it reuses the same slots.
    _prefabCache.ForEach([](ModelPrefab& prefab) {
        prefab.gpuResourcesReady = false;
        for (auto& part: prefab.parts) {
            part.mesh                            = {};
            part.defaultMaterial.pipeline        = PipelineID {};
            part.defaultMaterial.prePassPipeline = PipelineID {};
        }
    });
    _renderContext = nullptr;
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
    _prefabCache.Clear();
    _environmentImages.Clear();
}

uint32_t AssetManager::GetCachedPrefabs(ModelPrefab** outPrefabs, uint32_t maxCount) {
    return _prefabCache.GetAll(outPrefabs, maxCount);
}

auto AssetManager::CacheEnvironmentImage(std::string_view key, EnvironmentImage image) -> bool {
    if (key.empty() || image.width == 0 || image.height == 0 || static_cast<size_t>(image.width) > std::numeric_limits<size_t>::max() / 4u / image.height ||
        image.rgba.size() != static_cast<size_t>(image.width) * image.height * 4u ||
        (!image.lightingRgba.empty() && image.lightingRgba.size() != image.rgba.size()) || (image.hasSun && image.lightingRgba.empty())) {
        return false;
    }
    if (image.hasSun) {
        float directionLength = 0.0f;
        for (int c = 0; c < 3; ++c) {
            const float dir      = image.sun.direction[c];
            const float strength = image.sun.irradiance[c];
            if (!std::isfinite(dir) || !std::isfinite(strength) || strength < 0.0f) {
                return false;
            }
            directionLength += dir * dir;
        }
        if (!std::isfinite(directionLength) || std::abs(directionLength - 1.0f) > 0.01f) {
            return false;
        }
        for (const auto& coeff: image.sun.diffuseSH) {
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
            .sun          = image.hasSun ? Optional<const EnvironmentSun&>(image.sun) : Optional<const EnvironmentSun&> {},
            .width        = image.width,
            .height       = image.height,
            .contentHash  = image.contentHash,
        };
    });
}

} // namespace ZHLN
