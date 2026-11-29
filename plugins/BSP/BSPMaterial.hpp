// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "BSPGeometry.hpp"
#include "StudioMaterial.hpp"
#include <Zahlen/Math/Geometry2D.hpp>
namespace ZHLN::BSP::BSPMaterial {
template <typename Upload>
auto Resolve(Upload&& upload, const SourceVFS& vfs, const MaterialStreams& part, const VMTMaterial* vmt) -> ResolvedSourceMaterial {
    if (part.materialName.starts_with("tools/")) {
        return ResolvedSourceMaterial {.config = COM::MaterialConfig::Unlit({0.4f, 0.4f, 0.4f, 1.0f})};
    }

    // Neutral grey, not white: this desc is what ships when the VMT cannot be
    // found or parsed, and a pure-white fallback turns every missing material
    // into a blinding surface under direct light.
    ResolvedSourceMaterial desc {.config = COM::MaterialConfig::Basic({0.5f, 0.5f, 0.5f, 1.0f}, 0.8f, 0.0f, false)};

    if (vmt == nullptr) {
        return desc;
    }

    const VMTMaterial& material = *vmt;
    desc.config.baseColor          = {material.baseColor.x, material.baseColor.y, material.baseColor.z, material.baseColor.w};
    desc.config.doubleSided        = material.noCull || part.forceDoubleSided;
    if (material.isTranslucent) {
        desc.config.alphaBlend = true;
        desc.config.alphaMode  = 2;
    } else if (material.isAlphaTest) {
        desc.config.alphaMode   = 1;
        desc.config.alphaCutoff = material.alphaCutoff;
    }

    // Resolve base texture (albedo)
    if (!material.baseTexture.empty()) {
        const auto texPath = vfs.ResolveTexture(material.baseTexture);
        if (texPath.has_value()) {
            const auto texBytes = vfs.ReadFile(*texPath);
            if (texBytes.has_value()) {
                desc.config.albedoMap = StudioMaterial::LoadTextureFromBytes(upload, material.baseTexture, *texBytes, true);
            }
        }
        if (desc.config.albedoMap == TextureID::Invalid) {
            desc.config.baseColor.x *= 0.25f;
            desc.config.baseColor.y *= 0.25f;
            desc.config.baseColor.z *= 0.25f;
        }
    }

    // Resolve normal/bump map.
    if (!material.bumpMap.empty()) {
        const auto bumpPath = vfs.ResolveTexture(material.bumpMap);
        if (bumpPath.has_value()) {
            const auto bumpBytes = vfs.ReadFile(*bumpPath);
            if (bumpBytes.has_value()) {
                desc.config.normalMap = StudioMaterial::LoadTextureFromBytes(upload, material.bumpMap, *bumpBytes, false, true);
            }
        }
    }

    // Source self-illumination is normally masked.
    if (const auto mask = material.Find("$selfillummask"); mask && !mask->empty()) {
        if (const auto maskPath = vfs.ResolveTexture(*mask); maskPath) {
            if (const auto maskBytes = vfs.ReadFile(*maskPath); maskBytes) {
                desc.config.emissiveMap = StudioMaterial::LoadTextureFromBytes(upload, *mask, *maskBytes, true);
            }
        }
    } else if (material.Find("$selfillum").has_value()) {
        desc.config.emissiveMap = desc.config.albedoMap;
    }

    // Shader class + emission, through the rules every material pass shares.
    ApplyVmtLighting(vfs, material, desc);

    return desc;
}

} // namespace ZHLN::BSP::BSPMaterial
