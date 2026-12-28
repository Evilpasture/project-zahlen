// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#include "Assets.hpp"
#include <Zahlen/COM/IAssetLibrary.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/COM/IServiceRegistry.hpp>
#include <Zahlen/COM/ISimulation.hpp>
#include <Zahlen/Render/MeshUpload.hpp>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Core/COM/Ref.hpp>
#include <algorithm>
#include <array>
#include <cmath>
namespace ZHLN::GLTF {
namespace {
// The graphics device answers in COM::Error; this importer answers in
// ImportError. A null handle, an exhausted allocator and a lost device all mean
// the upload did not happen. ImportError has no spelling for the device's own
// rejections, so they land on UploadFailed rather than on a code this importer
// would have to invent a meaning for -- and nothing on this path Logs, so the
// description promises no line.
[[nodiscard]] auto MapComError(const COM::Error /*err*/) noexcept -> ImportError {
    return ImportError::UploadFailed;
}

struct Pending {
    IGraphicsDevice&   graphics;
    std::vector<MeshBuffers> meshes;
    std::vector<MaterialID> materials;
    std::vector<TextureID>  textures;
    bool                    committed = false;
    ~Pending() {
        if (committed)
            return;
        for (const auto& mesh: meshes)
            MeshUpload::Destroy(graphics, mesh);
        for (const auto mat: materials)
            graphics.UnregisterMaterial(mat);
        for (const auto texture: textures)
            graphics.UnloadTexture(texture);
    }
};

void BindMaterialSlotTexture(MaterialDocument& mat, MaterialTextureSlot slot, TextureID tex) noexcept {
    switch (slot) {
        case MaterialTextureSlot::Albedo:
            mat.config.albedoMap = tex;
            break;
        case MaterialTextureSlot::Normal:
            mat.config.normalMap = tex;
            break;
        case MaterialTextureSlot::Pbr:
            mat.config.pbrMap = tex;
            break;
        case MaterialTextureSlot::Emissive:
            mat.config.emissiveMap = tex;
            break;
        case MaterialTextureSlot::Occlusion:
            mat.config.occlusionMap = tex;
            break;
        case MaterialTextureSlot::Clearcoat:
            if (!mat.clearcoat) mat.clearcoat.emplace();
            mat.clearcoat->clearcoatMap = tex;
            break;
        case MaterialTextureSlot::ClearcoatRoughness:
            if (!mat.clearcoat) mat.clearcoat.emplace();
            mat.clearcoat->clearcoatRoughnessMap = tex;
            break;
        case MaterialTextureSlot::ClearcoatNormal:
            if (!mat.clearcoat) mat.clearcoat.emplace();
            mat.clearcoat->clearcoatNormalMap = tex;
            break;
        case MaterialTextureSlot::Anisotropy:
            if (!mat.anisotropy) mat.anisotropy.emplace();
            mat.anisotropy->anisotropyMap = tex;
            break;
        case MaterialTextureSlot::Iridescence:
            if (!mat.iridescence) mat.iridescence.emplace();
            mat.iridescence->iridescenceMap = tex;
            break;
        case MaterialTextureSlot::FilmThickness:
            if (!mat.iridescence) mat.iridescence.emplace();
            mat.iridescence->filmThicknessMap = tex;
            break;
        case MaterialTextureSlot::VolumeThickness:
            if (!mat.transmission) mat.transmission.emplace();
            mat.transmission->volumeThicknessMap = tex;
            break;
        case MaterialTextureSlot::SheenColor:
            if (!mat.sheen) mat.sheen.emplace();
            mat.sheen->sheenColorMap = tex;
            break;
        case MaterialTextureSlot::SheenRoughness:
            if (!mat.sheen) mat.sheen.emplace();
            mat.sheen->sheenRoughnessMap = tex;
            break;
        case MaterialTextureSlot::Transmission:
            if (!mat.transmission) mat.transmission.emplace();
            mat.transmission->transmissionMap = tex;
            break;
        case MaterialTextureSlot::Specular:
            if (!mat.specular) mat.specular.emplace();
            mat.specular->specularMap = tex;
            break;
    }
}

[[nodiscard]] auto CreateGLTFMaterial(IGraphicsDevice& graphics, const MaterialDocument& doc) noexcept -> COM::Result<MaterialID> {
    const MaterialSamplerOverrides   samplerView {.samplers = doc.samplers};
    const MaterialTransformOverrides transformView {.transforms = doc.transforms};
    std::array<COM::ChainInNode, 9>       nodes {};
    size_t                                count = 0;
    const auto                            push  = [&]<COM::ChainPayload T>(const T& payload) noexcept {
        nodes[count] = COM::MakeInNode(payload);
        if (count > 0) nodes[count - 1].pNext = &nodes[count];
        ++count;
    };
    push(doc.config);
    if (doc.clearcoat) push(*doc.clearcoat);
    if (doc.transmission) push(*doc.transmission);
    if (doc.iridescence) push(*doc.iridescence);
    if (doc.sheen) push(*doc.sheen);
    if (doc.anisotropy) push(*doc.anisotropy);
    if (doc.specular) push(*doc.specular);
    if (!doc.samplers.empty()) push(samplerView);
    if (!doc.transforms.empty()) push(transformView);
    return graphics.CreateMaterial(&nodes[0]);
}
struct Replacement {
    uint64_t revision;
};
auto UploadImpl(
    IAssetLibrary&   assets,
    IGraphicsDevice& graphics,
    ISimulation*     simulation,
    const Document&       document,
    UploadOptions         options,
    const Replacement*    replacement
) -> std::expected<Asset, ImportError> {
    const auto& path = document.virtualPath;
    if (path.empty() || path.size() >= 256 || path.find('\0') != std::string::npos)
        return std::unexpected(ImportError::UploadRejected);
    const auto existingId = assets.FindPrefab(std::string_view(path));
    if (const auto cached = assets.DescribePrefab(existingId); cached.HasValue()) {
        if (cached.Value().emissiveFactorScale != document.options.emissiveFactorScale ||
            cached.Value().maxTextureDimension != document.options.maxTextureDimension)
            return std::unexpected(ImportError::UploadRejected);
        if (!replacement) {
            return Asset {.id = existingId};
        }
        if (cached.Value().gpuRevision != replacement->revision || cached.Value().partCount != document.parts.size())
            return std::unexpected(ImportError::UploadRejected);
    } else if (replacement)
        return std::unexpected(ImportError::PrefabNotCached);
    for (const auto& part: document.parts)
        if (part.primitive >= document.primitives.size())
            return std::unexpected(ImportError::UploadRejected);
    for (const auto& p: document.primitives) {
        if (p.positions.empty() || p.positions.size() > UINT32_MAX || p.indices.size() > UINT32_MAX || p.tangentFrames.size() != p.positions.size() ||
            p.surfaces.size() != p.positions.size() || (!p.skins.empty() && p.skins.size() != p.positions.size()) || p.activeMorphCount > 4 ||
            p.morphDeltas.size() != size_t(p.activeMorphCount) * p.positions.size() * 4)
            return std::unexpected(ImportError::UploadRejected);
        for (const auto index: p.indices)
            if (index >= p.positions.size())
                return std::unexpected(ImportError::UploadRejected);
        for (const auto& binding: p.textures)
            if (!binding.hasSlot || static_cast<size_t>(binding.slot) >= kMaterialTextureSlotCount || binding.imageIndex >= document.textures.size())
                return std::unexpected(ImportError::UploadRejected);
    }
    Pending                pending {graphics};
    std::vector<TextureID> textures(document.textures.size(), TextureID {});
    for (size_t i = 0; i < textures.size(); ++i) {
        const auto& image = document.textures[i];
        if (image.rgba.empty())
            continue; // original best-effort image policy
        if (!image.extent.width || !image.extent.height || uint64_t(image.extent.width) * image.extent.height * 4 != image.rgba.size())
            return std::unexpected(ImportError::UploadRejected);
        const auto texture = graphics.CreateTexture(
            image.extent,
            image.rgba,
            image.isSRGB ? TextureFormat::RGBA8_SRGB : TextureFormat::RGBA8_UNorm
        );
        if (!texture.HasValue())
            return std::unexpected(MapComError(texture.Error()));
        textures[i] = texture.Value();
        if (std::find(pending.textures.begin(), pending.textures.end(), texture.Value()) == pending.textures.end())
            pending.textures.push_back(texture.Value());
    }
    ISimulation* const sim = (!replacement && options.buildColliders) ? simulation : nullptr;
    struct ShapeRollback {
        ISimulation*                      simulation = nullptr;
        std::vector<Physics::CollisionShapeID> shapes     {};
        bool                                   committed  = false;
        ~ShapeRollback() noexcept {
            if (!committed && simulation != nullptr) {
                for (const auto id: shapes) {
                    simulation->DestroyTriangleMeshShape(id);
                }
            }
        }
    } pendingShapes {.simulation = sim};
    std::vector<uint32_t>                  morphOffsets;
    std::vector<Physics::CollisionShapeID> collisions;
    for (size_t i = 0; i < document.primitives.size(); ++i) {
        const auto& p = document.primitives[i];
        // The importer owns what it decoded: it uploads the streams itself and
        // keeps the buffers, so there is nothing to register and nothing to
        // resolve later.
        auto streams = MeshUpload::Streams::From(p.positions, p.indices, p.tangentFrames, p.surfaces, p.skins);
        if (!p.meshlets.Empty() && !p.meshlets.vertices.empty() && !p.meshlets.triangles.empty()) {
            streams = streams.WithMeshlets(p.meshlets);
        }
        streams.buildBLAS = options.buildBLAS;
        const auto mesh   = MeshUpload::Upload(graphics, streams);
        if (!mesh.HasValue())
            return std::unexpected(ImportError::UploadFailed);
        pending.meshes.push_back(mesh.Value());
        auto desc = p.material;
        for (const auto& binding: p.textures)
            BindMaterialSlotTexture(desc, binding.slot, textures[binding.imageIndex]);
        const auto material = CreateGLTFMaterial(graphics, desc);
        if (!material.HasValue())
            return std::unexpected(MapComError(material.Error()));
        pending.materials.push_back(material.Value());
        uint32_t offset = 0;
        if (p.activeMorphCount) {
            const auto allocation = graphics.AllocateMorphDeltas(p.morphDeltas);
            if (!allocation.HasValue())
                return std::unexpected(MapComError(allocation.Error()));
            offset = allocation.Value();
        }
        morphOffsets.push_back(offset);
        Physics::CollisionShapeID collision {};
        if (!replacement && options.buildColliders && p.wantsMeshCollider && !p.indices.empty()) {
            if (!sim)
                return std::unexpected(ImportError::UploadRejected);
            std::vector<FVec3> vertices;
            vertices.reserve(p.positions.size());
            for (const auto& v: p.positions)
                vertices.push_back({v.position[0], v.position[1], v.position[2]});
            const auto created = sim->CreateTriangleMeshShape(
                COM::Span<const FVec3>(vertices.data(), vertices.size()),
                COM::Span<const uint32_t>(p.indices.data(), p.indices.size())
            );
            if (!created.HasValue())
                return std::unexpected(ImportError::UploadRejected);
            collision = created.Value();
            pendingShapes.shapes.push_back(collision);
        }
        collisions.push_back(collision);
    }
    if (replacement) {
        std::vector<PrefabPartGPUInfo> parts;
        for (size_t i = 0; i < document.parts.size(); ++i) {
            const auto primitive = document.parts[i].primitive;
            const auto key       = path + "#part" + std::to_string(i);
            parts.push_back(
                {.meshKey          = assets.AssetHash(std::string_view(key)),
                 .mesh             = pending.meshes[primitive],
                 .material         = pending.materials[primitive],
                 .morphOffset      = morphOffsets[primitive],
                 .activeMorphCount = document.primitives[primitive].activeMorphCount}
            );
        }
        const auto revision = assets.ReplacePrefabGPUResources(
            COM::InChain(
                PrefabGPUReplacementInfo {
                    .id = existingId, .expectedRevision = replacement->revision, .parts = parts
                }
            )
        );
        if (!revision.HasValue())
            return std::unexpected(ImportError::UploadRejected);
        pending.committed = true;
        // Registered materials hold +1 refs on every bound TextureID; drop the
        // uploader's initial texture creation refs immediately (stateless upload).
        for (const auto texture: pending.textures) {
            graphics.UnloadTexture(texture);
        }
        return Asset {
            .id          = existingId,
            .gpuRevision = revision.Value(),
        };
    }
    std::vector<PrefabPartInfo>        parts;
    std::vector<PrefabCSGModifierInfo> csg;
    for (size_t i = 0; i < document.parts.size(); ++i) {
        const auto&         source    = document.parts[i];
        const auto&         primitive = document.primitives[source.primitive];
        const auto          key       = path + "#part" + std::to_string(i);
        PrefabPartInfo part {
            .name                = source.name,
            .meshKey             = assets.AssetHash(std::string_view(key)),
            .materialAsset       = pending.materials[source.primitive],
            .mesh                = pending.meshes[source.primitive],
            .isSkinned           = source.isSkinned,
            .nodeIndex           = source.nodeIndex,
            .skeletonIndex       = source.skeletonIndex,
            .morphOffset         = morphOffsets[source.primitive],
            .activeMorphCount    = primitive.activeMorphCount,
            .defaultMorphWeights = source.defaultMorphWeights,
            .boundingRadius      = primitive.boundingRadius,
            .localMin            = primitive.localMin,
            .localMax            = primitive.localMax,
            .collision           = collisions[source.primitive],
        };
        if (options.buildColliders) {
            part.boxCollider = PrefabBoxCollider {
                .halfExtents = {
                    std::max(0.01f, (primitive.localMax.x - primitive.localMin.x) * 0.5f),
                    std::max(0.01f, (primitive.localMax.y - primitive.localMin.y) * 0.5f),
                    std::max(0.01f, (primitive.localMax.z - primitive.localMin.z) * 0.5f),
                },
                .center = (primitive.localMax + primitive.localMin) * 0.5f,
            };
        }
        part.csgModifiers = {static_cast<uint32_t>(csg.size()), static_cast<uint32_t>(source.csgModifiers.size())};
        for (const auto& modifier: source.csgModifiers)
            csg.push_back({modifier.operation, String64(modifier.operand_name.c_str())});
        parts.push_back(part);
    }
    std::vector<PrefabSkeletonInfo> skeletons;
    std::vector<PrefabJointInfo>    joints;
    for (const auto& source: document.skeletons) {
        skeletons.push_back({source.name, {static_cast<uint32_t>(joints.size()), static_cast<uint32_t>(source.joints.size())}});
        for (const auto& joint: source.joints)
            joints.push_back({joint.name, joint.parentIndex, joint.nodeIndex, joint.inverseBindMatrix});
    }
    std::vector<PrefabAnimationInfo> animations;
    std::vector<PrefabChannelInfo>   channels;
    std::vector<float>                    times, values;
    for (const auto& clip: document.animations) {
        animations.push_back({clip.name, clip.duration, {static_cast<uint32_t>(channels.size()), static_cast<uint32_t>(clip.channels.size())}});
        for (const auto& channel: clip.channels) {
            channels.push_back(
                {channel.targetNodeIndex,
                 channel.path,
                 channel.interpolation,
                 {static_cast<uint32_t>(times.size()), static_cast<uint32_t>(channel.keyTimes.size())},
                 {static_cast<uint32_t>(values.size()), static_cast<uint32_t>(channel.keyValues.size())}}
            );
            times.insert(times.end(), channel.keyTimes.begin(), channel.keyTimes.end());
            values.insert(values.end(), channel.keyValues.begin(), channel.keyValues.end());
        }
    }
    const auto registered = assets.RegisterPrefab(
        COM::InChain(
            PrefabRegistrationInfo {
                .virtualPath         = std::string_view(path),
                .emissiveFactorScale = document.options.emissiveFactorScale,
                .maxTextureDimension = document.options.maxTextureDimension,
                .nodes               = document.nodes,
                .parts               = parts,
                .skeletons           = skeletons,
                .joints              = joints,
                .animations          = animations,
                .channels            = channels,
                .keyTimes            = times,
                .keyValues           = values,
                .lights              = document.lights,
                .csgModifiers        = csg
            }
        )
    );
    if (!registered.HasValue())
        return std::unexpected(ImportError::UploadRejected);
    pending.committed       = true;
    pendingShapes.committed = true;
    // Registered materials hold +1 refs on every bound TextureID; drop the
    // uploader's initial texture creation refs immediately (stateless upload).
    for (const auto texture: pending.textures) {
        graphics.UnloadTexture(texture);
    }
    const auto info = assets.DescribePrefab(registered.Value());
    return Asset {
        .id          = registered.Value(),
        .gpuRevision = info.Value().gpuRevision,
    };
}
} // namespace

auto Upload(
    IAssetLibrary&   assets,
    IGraphicsDevice& graphics,
    ISimulation*     simulation,
    const Document&       document,
    UploadOptions         options
) -> std::expected<Asset, ImportError> {
    return UploadImpl(assets, graphics, simulation, document, options, nullptr);
}

auto RebuildGPUResources(IEngine& engine, const Document& document, Asset& asset, UploadOptions options) -> std::expected<void, ImportError> {
    IServiceRegistry* services = engine.Services();
    auto                   assetsRef = services != nullptr ? services->Query<IAssetLibrary>() : COM::Ref<IAssetLibrary> {};
    if (!assetsRef)
        return std::unexpected(ImportError::UploadRejected);
    auto& assets = *assetsRef;
    if (!asset.id.IsValid() || asset.id != assets.FindPrefab(std::string_view(document.virtualPath)))
        return std::unexpected(ImportError::UploadRejected);
    const Replacement replacement {asset.gpuRevision};
    auto              uploaded = UploadImpl(assets, *engine.Graphics(), engine.Simulation(), document, options, &replacement);
    if (!uploaded)
        return std::unexpected(uploaded.error());
    asset = std::move(*uploaded);
    return {};
}
} // namespace ZHLN::GLTF
