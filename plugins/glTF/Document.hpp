// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Options.hpp"
#include <Zahlen/COM/AssetTypes.hpp>
#include <Zahlen/COM/IAssetFileProvider.hpp>
#include <Zahlen/COM/Types.hpp>
#include <FileSystem/VFS.hpp>
#include <Zahlen/Math/Geometry2D.hpp>
#include <Zahlen/Render/Meshlet.hpp>
#include <Zahlen/Render/SkeletalAnimation.hpp>
#include <Zahlen/Render/Types.hpp>
#include <Zahlen/Render/Vertex.hpp>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <vector>
namespace ZHLN {
struct ITaskSystem;
} // namespace ZHLN

namespace ZHLN::GLTF {
enum class ImportError : uint8_t {
    ParseFailed = 1,
    FileNotFound ZHLN_ANNOTATION(ZHLN::Description<"The document or one of its external dependencies is not in the provider"> {}),
    BufferReadFailed,
    InvalidDocument,
    UploadRejected ZHLN_ANNOTATION(ZHLN::Description<"The asset library rejected the upload: bad path, or a cached prefab disagrees with the document"> {}),
    PrefabNotCached ZHLN_ANNOTATION(ZHLN::Description<"A replacement upload named a prefab the library does not have"> {}),
    UploadFailed    ZHLN_ANNOTATION(ZHLN::Description<"A texture, mesh, morph target or material upload failed, and its COM code has no exact spelling here"> {}),
};
struct TextureDocument {
    Extent2D             extent {};
    bool                 isSRGB = true;
    std::vector<uint8_t> rgba;
};
// Host-only typed binding; no synthetic GPU handle is used for a CPU image ID.
// Slot-keyed so GLTFDocument carries orthogonal COM material slices.
struct TextureBinding {
    MaterialTextureSlot slot       = MaterialTextureSlot::Albedo;
    bool                hasSlot    = false;
    uint32_t            imageIndex = 0;
};
struct MaterialDocument {
    MaterialConfig                          config {};
    std::optional<Material::Clearcoat>    clearcoat {};
    std::optional<Material::Transmission> transmission {};
    std::optional<Material::Iridescence>  iridescence {};
    std::optional<Material::Sheen>        sheen {};
    std::optional<Material::Anisotropy>   anisotropy {};
    std::optional<Material::Specular>     specular {};
    std::vector<MaterialSlotSampler>        samplers;
    std::vector<MaterialSlotTransform>      transforms;
};
struct PrimitiveDocument {
    std::vector<VertexPosition>     positions;
    std::vector<VertexTangentFrame> tangentFrames;
    std::vector<VertexSurface>      surfaces;
    std::vector<VertexSkin>         skins;
    std::vector<uint32_t>           indices;
    MeshletBuildResult              meshlets;
    MaterialDocument                material {};
    std::vector<TextureBinding>     textures;
    std::vector<float>              morphDeltas;
    uint32_t                        activeMorphCount = 0;
    float                           boundingRadius   = 1;
    FVec3                           localMin {}, localMax {};
    bool                            wantsMeshCollider = false;
};
struct PartDocument {
    String64                 name;
    uint32_t                 primitive = 0;
    int32_t                  nodeIndex = -1, skeletonIndex = -1;
    bool                     isSkinned = false;
    FVec4                    defaultMorphWeights {};
    std::vector<CSGModifier> csgModifiers;
};
struct Document {
    std::string                       virtualPath;
    ImportOptions                     options {};
    std::vector<PrefabNodeInfo>  nodes;
    std::vector<Skeleton>             skeletons;
    std::vector<AnimationClip>        animations;
    std::vector<PrefabLightInfo> lights;
    std::vector<TextureDocument>      textures;
    std::vector<PrimitiveDocument>    primitives; // shared source primitives uploaded once
    std::vector<PartDocument>         parts;      // one instance binding per source node
    std::vector<std::string>          warnings;   // advisory import diagnostics (unsupported extensions, skipped data)
};
// All parse products own their CPU data; no cgltf pointer or input-byte borrow
// survives this call. External .bin and image URIs resolve relative to
// `virtualPath` strictly through the provided file source (`files`, the host's
// provider, or a core `vfs` for the cook tools); self-contained .glb / data-URI
// payloads succeed with a null source.
[[nodiscard]] auto Decode(
    std::span<const uint8_t>  bytes,
    std::string_view          virtualPath,
    ImportOptions             options = {},
    const IAssetFileProvider* files   = nullptr,
    const ITaskSystem*        tasks   = nullptr
) -> std::expected<Document, ImportError>;

[[nodiscard]] auto Decode(
    std::span<const uint8_t>     bytes,
    std::string_view             virtualPath,
    ImportOptions                options,
    const FS::VirtualFileSystem* vfs,
    const ITaskSystem*           tasks = nullptr
) -> std::expected<Document, ImportError>;

// Strict read: reads `virtualPath` and all relative external dependencies
// through `files` (the host's provider) or `vfs` (core, for cook tools). Never
// touches the OS filesystem directly.
[[nodiscard]] auto Read(
    const IAssetFileProvider& files,
    std::string_view          virtualPath,
    ImportOptions             options = {},
    const ITaskSystem*        tasks   = nullptr
) -> std::expected<Document, ImportError>;

[[nodiscard]] auto Read(
    const FS::VirtualFileSystem& vfs,
    std::string_view             virtualPath,
    ImportOptions                options = {},
    const ITaskSystem*           tasks   = nullptr
) -> std::expected<Document, ImportError>;
} // namespace ZHLN::GLTF
