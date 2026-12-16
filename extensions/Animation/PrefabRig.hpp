// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <Zahlen/COM/AssetTypes.hpp>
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
    uint64_t                               hash = 0;
    uint64_t                               revision = 0;
    std::vector<PrefabNodeInfo>       nodes;
    std::vector<PrefabPartBoundsInfo> parts;
    std::vector<Skeleton>                  skeletons;
    std::vector<AnimationClip>             animations;
};

[[nodiscard]] std::optional<PrefabRig> LoadPrefabRig(const IAssetLibrary& assets, uint64_t hash);

} // namespace ZHLN::Animation
