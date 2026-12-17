// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/COM/Types.hpp>
#include <glTF/GLTFAssets.hpp>
#include <span>
#include <vector>

namespace ZHLN::Samples {

[[nodiscard]] inline auto IsHeadless(IEngine& engine) noexcept -> bool {
    return engine.Graphics()->GetDeviceInfo().presentationMode == PresentationMode::OffscreenOnly;
}

inline void UnloadTextures(IGraphicsDevice& graphics, std::span<const TextureID> textures) noexcept {
    for (const TextureID tex: textures) {
        if (tex != TextureID {}) {
            graphics.UnloadTexture(tex);
        }
    }
}

inline void UnloadTextures(IGraphicsDevice& graphics, std::vector<TextureID>& textures) noexcept {
    UnloadTextures(graphics, std::span<const TextureID>(textures));
    textures.clear();
}

inline void UnloadAsset(IGraphicsDevice& graphics, GLTF::Asset& asset) noexcept {
    if (asset.ownsResources) {
        UnloadTextures(graphics, std::span<const TextureID>(asset.textures));
    }
    asset = {};
}

} // namespace ZHLN::Samples
