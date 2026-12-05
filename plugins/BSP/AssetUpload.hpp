// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "BSPRead.hpp"
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/Render/MeshUpload.hpp>
#include <vector>
namespace ZHLN::BSP::AssetAuthoring {
// Before registration this scope owns all uploaded meshes/textures. A failed
// later material, collision or registration operation cannot leak GPU buffers.
// On success the cache takes meshes; the caller receives the texture manifest.
struct Upload {
    COM::IGraphicsDevice&   graphics;
    std::vector<MeshBuffers> meshes;
    std::vector<MaterialID> materials;
    std::vector<TextureID>  textures;
    bool                    committed = false;
    ~Upload() {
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

// The graphics device answers in COM::Error; this plugin's authoring API answers
// in its own Error. A code with an exact spelling here keeps its name -- a null
// handle and an invalid descriptor are the same two rejections on both sides, and
// flattening them into "the upload failed" threw away the one distinction a
// caller can act on. Everything else (an exhausted allocator, a lost device, an
// engine-private failure) lands on UploadFailed, because inventing a meaning for
// it here would be the lie the two-vocabulary rule exists to prevent. Nothing on
// this path writes to the log, so UploadFailed's description does not claim one
// does; only SubsystemFailure has a reason written down already, by the bridge
// that erased it.
[[nodiscard]] inline auto MapComError(const COM::Error err) noexcept -> Error {
    switch (err) {
        case COM::Error::InvalidArgument:
        case COM::Error::NullArgument: return Error::InvalidArgument;
        default:                       return Error::UploadFailed;
    }
}

} // namespace ZHLN::BSP::AssetAuthoring
