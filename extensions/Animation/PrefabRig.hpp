// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <Zahlen/COM/AssetTypes.hpp>
#include <Zahlen/Asset/AssetID.hpp>
#include <Zahlen/Render/SkeletalAnimation.hpp>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace ZHLN {
struct IAssetLibrary;
} // namespace ZHLN

namespace ZHLN::Animation {

struct PrefabRig {
    std::string                            virtualPath;
    AssetID                                hash {};
    uint64_t                               revision = 0;
    std::vector<PrefabNodeInfo>       nodes;
    std::vector<PrefabPartBoundsInfo> parts;
    std::vector<Skeleton>                  skeletons;
    std::vector<AnimationClip>             animations;
};

[[nodiscard]] std::optional<PrefabRig> LoadPrefabRig(const IAssetLibrary& assets, AssetID hash);

} // namespace ZHLN::Animation
