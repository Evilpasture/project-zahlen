// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "BSPRead.hpp"
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <vector>
namespace ZHLN::BSP::AssetAuthoring {
// Before registration this scope owns all uploaded meshes/textures. A failed
// later material, collision or registration operation cannot leak GPU buffers.
// On success the cache takes meshes; the caller receives the texture manifest.
struct Upload {
    COM::IGraphicsDevice&   graphics;
    std::vector<MeshID>     meshes;
    std::vector<MaterialID> materials;
    std::vector<TextureID>  textures;
    bool                    committed = false;
    ~Upload() {
        if (committed)
            return;
        for (const auto mesh: meshes)
            graphics.DestroyMesh(mesh);
        for (const auto mat: materials)
            graphics.UnregisterMaterial(mat);
        for (const auto texture: textures)
            graphics.UnloadTexture(texture);
    }
};

// The graphics device answers in COM::Error; this plugin's authoring API answers
// in its own Error. A null handle, an exhausted allocator and a lost device all
// mean the same thing here -- the upload did not happen -- and the engine has
// already logged which one it was, so nothing is gained by splitting COM's nine
// codes into codes this enum would have to invent meanings for.
[[nodiscard]] inline auto MapComError(const COM::Error /*err*/) noexcept -> Error {
    return Error::UploadFailed;
}

} // namespace ZHLN::BSP::AssetAuthoring
