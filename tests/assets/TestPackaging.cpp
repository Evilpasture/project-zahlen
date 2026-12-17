// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "TestsFramework.hpp"
#include <FileSystem/VFS.hpp>
#include <Zahlen/Core/Hash.hpp>
#include <expected>

// Packed binary wire-format layouts (`.pak`, `.zfont`, `.zmesh`, `.zanim`,
// cooked radiance) are private to their codecs/cookers
// (`extensions/FileSystem/PakFormat.hpp`, `extensions/FontCodec/FontFormat.hpp`,
// `plugins/AssetCooking/CookedFormats.hpp`,
// `plugins/AssetCooking/CookedRadianceFormat.hpp`) and assert their own sizes
// where defined.

namespace {

struct PackagingTestSuite {
    struct Tests {
        std::expected<void, ZHLN::Test::TestFailure> asset_id_and_path_hashing() {
            uint64_t hash1 = ZHLN::Hash64("models/player.glb");
            uint64_t hash2 = ZHLN::Hash64("models/player.glb");
            uint64_t hash3 = ZHLN::Hash64("textures/albedo.png");

            ZHLN::Test::ExpectEq(hash1, hash2);
            ZHLN::Test::ExpectNe(hash1, hash3);

            uint64_t id1 = ZHLN::Hash64("Mesh_LOD0");
            uint64_t id2 = ZHLN::Hash64("Mesh_LOD0");
            ZHLN::Test::ExpectEq(id1, id2);

            return {};
        }
    };
};

} // namespace
