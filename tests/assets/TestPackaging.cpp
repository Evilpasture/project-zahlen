// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "TestsFramework.hpp"
#include <FileSystem/VFS.hpp>
#include <Zahlen/Render/CookedFormats.hpp>
#include <Zahlen/Asset/AssetID.hpp>
#include <expected>

namespace {

struct PackagingTestSuite {
    struct Tests {
        std::expected<void, ZHLN::Test::TestFailure> asset_id_and_path_hashing() {
            uint64_t hash1 = ZHLN::HashAssetPath("models/player.glb");
            uint64_t hash2 = ZHLN::HashAssetPath("models/player.glb");
            uint64_t hash3 = ZHLN::HashAssetPath("textures/albedo.png");

            ZHLN::Test::ExpectEq(hash1, hash2);
            ZHLN::Test::ExpectNe(hash1, hash3);

            ZHLN::AssetID id1 = ZHLN::HashAssetID("Mesh_LOD0");
            ZHLN::AssetID id2 = ZHLN::HashAssetID("Mesh_LOD0");
            ZHLN::Test::ExpectEq(id1, id2);

            return {};
        }

        std::expected<void, ZHLN::Test::TestFailure> binary_header_abi_packing() {
            // Packed binary disk layout ABI verification. The `.pak` layout is
            // not here: it is private to the VFS (extensions/FileSystem/PakFormat.hpp)
            // and asserts its own sizes where it is defined, so a public header
            // no longer promises an archive's byte offsets.
            ZHLN::Test::ExpectEq(sizeof(ZHLN::CookedTextureHeader), 28u);
            // v4 header: +12 bytes of VK_EXT_mesh_shader stream counts
            ZHLN::Test::ExpectEq(sizeof(ZHLN::CookedMeshHeader), 56u);
            ZHLN::Test::ExpectEq(sizeof(ZHLN::CookedAnimHeader), 20u);

            return {};
        }
    };
};

} // namespace
