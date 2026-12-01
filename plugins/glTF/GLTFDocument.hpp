// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "GLTFOptions.hpp"
#include <Zahlen/COM/AssetTypes.hpp>
#include <Zahlen/COM/IAssetFileProvider.hpp>
#include <Zahlen/COM/IAssetLibrary.hpp>
#include <Zahlen/COM/Types.hpp>
#include <Zahlen/Core/ErrorCode.hpp>
#include <Zahlen/FileSystem/VFS.hpp>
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
namespace ZHLN::GLTF {
enum class ImportError : uint8_t { ParseFailed = 1, BufferReadFailed, InvalidDocument };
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
    COM::MaterialConfig                          config {};
    std::optional<COM::MaterialClearcoatDesc>    clearcoat {};
    std::optional<COM::MaterialTransmissionDesc> transmission {};
    std::optional<COM::MaterialIridescenceDesc>  iridescence {};
    std::optional<COM::MaterialSheenDesc>        sheen {};
    std::optional<COM::MaterialAnisotropyDesc>   anisotropy {};
    std::optional<COM::MaterialSpecularDesc>     specular {};
    std::vector<COM::MaterialSlotSampler>        samplers;
    std::vector<COM::MaterialSlotTransform>      transforms;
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
    std::vector<COM::PrefabNodeInfo>  nodes;
    std::vector<Skeleton>             skeletons;
    std::vector<AnimationClip>        animations;
    std::vector<COM::PrefabLightInfo> lights;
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
    std::span<const uint8_t>       bytes,
    std::string_view               virtualPath,
    ImportOptions                  options = {},
    const COM::IAssetFileProvider* files   = nullptr
) -> std::expected<Document, ErrorCode>;

// Kept for callers that still hold the engine's asset library; the plugin's own
// entry points use the provider overload above.
[[nodiscard]] auto Decode(
    std::span<const uint8_t>  bytes,
    std::string_view          virtualPath,
    ImportOptions             options,
    const COM::IAssetLibrary* assets
) -> std::expected<Document, ErrorCode>;

[[nodiscard]] auto Decode(
    std::span<const uint8_t>     bytes,
    std::string_view             virtualPath,
    ImportOptions                options,
    const FS::VirtualFileSystem* vfs
) -> std::expected<Document, ErrorCode>;

// Strict read: reads `virtualPath` and all relative external dependencies
// through `files` (the host's provider) or `vfs` (core, for cook tools). Never
// touches the OS filesystem directly.
[[nodiscard]] auto Read(
    const COM::IAssetFileProvider& files,
    std::string_view               virtualPath,
    ImportOptions                  options = {}
) -> std::expected<Document, ErrorCode>;

[[nodiscard]] auto Read(
    const COM::IAssetLibrary& assets,
    std::string_view          virtualPath,
    ImportOptions             options = {}
) -> std::expected<Document, ErrorCode>;

[[nodiscard]] auto Read(
    const FS::VirtualFileSystem& vfs,
    std::string_view             virtualPath,
    ImportOptions                options = {}
) -> std::expected<Document, ErrorCode>;
} // namespace ZHLN::GLTF
