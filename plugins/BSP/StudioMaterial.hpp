// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "VMTLighting.hpp"
#include "VTFDecoder.hpp"
#include <Image/Image.hpp>
#include <Zahlen/Math/Geometry2D.hpp>
#include <Zahlen/Render/Types.hpp>
#include <cstring>
#include <limits>
namespace ZHLN::BSP::StudioMaterial {
template <typename Upload>
auto LoadTextureFromBytes(Upload& upload, std::string_view name, std::span<const std::byte> bytes, bool isSRGB = true, bool sourceNormal = false) -> TextureID {
    const auto image = Image::DecodeRGBA8({reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size()});
    if (image) {
        const auto rgba = std::as_bytes(std::span(image->pixels));
        return upload(name, rgba, Extent2D {image->width, image->height}, isSRGB);
    }

    return TextureID::Invalid;
}

template <typename Upload>
auto Resolve(Upload&& upload, const SourceVFS& vfs, std::string_view materialName) -> ResolvedSourceMaterial {
    ResolvedSourceMaterial desc {.config = COM::MaterialConfig::Basic({1.0f, 1.0f, 1.0f, 1.0f}, 0.8f, 0.0f, false)};
    const auto             vmtPath = vfs.ResolveMaterial(materialName);
    if (!vmtPath.has_value()) {
        return desc;
    }

    const auto vmtBytes = vfs.ReadFile(*vmtPath);
    if (!vmtBytes.has_value() || vmtBytes->empty()) {
        return desc;
    }

    const std::string_view vmtText(reinterpret_cast<const char*>(vmtBytes->data()), vmtBytes->size());
    const auto             vmtMatExp = ResolveVmtMaterial(
        vmtText,
        [&vfs](std::string_view includePath) -> std::optional<std::string> {
            const auto includeBytes = vfs.ReadFile(std::string(includePath));
            if (!includeBytes.has_value() || includeBytes->empty()) {
                return std::nullopt;
            }
            return std::string(reinterpret_cast<const char*>(includeBytes->data()), includeBytes->size());
        }
    );
    if (!vmtMatExp.has_value()) {
        return desc;
    }

    const auto& vmt       = *vmtMatExp;
    desc.config.baseColor    = {vmt.baseColor.x, vmt.baseColor.y, vmt.baseColor.z, vmt.baseColor.w};
    desc.config.doubleSided  = vmt.noCull;
    if (vmt.isTranslucent) {
        desc.config.alphaBlend = true;
        desc.config.alphaMode  = 2;
    } else if (vmt.isAlphaTest) {
        desc.config.alphaMode   = 1;
        desc.config.alphaCutoff = vmt.alphaCutoff;
    }

    if (!vmt.baseTexture.empty()) {
        const auto texPath = vfs.ResolveTexture(vmt.baseTexture);
        if (texPath.has_value()) {
            const auto texBytes = vfs.ReadFile(*texPath);
            if (texBytes.has_value()) {
                desc.config.albedoMap = LoadTextureFromBytes(upload, vmt.baseTexture, *texBytes, true);
            }
        }
    }

    if (!vmt.bumpMap.empty()) {
        const auto bumpPath = vfs.ResolveTexture(vmt.bumpMap);
        if (bumpPath.has_value()) {
            const auto bumpBytes = vfs.ReadFile(*bumpPath);
            if (bumpBytes.has_value()) {
                desc.config.normalMap = LoadTextureFromBytes(upload, vmt.bumpMap, *bumpBytes, false, true);
            }
        }
    }

    ApplyVmtLighting(vfs, vmt, desc);

    return desc;
}

} // namespace ZHLN::BSP::StudioMaterial
