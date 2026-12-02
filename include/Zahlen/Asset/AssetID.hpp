// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <Zahlen/Core/Hash.hpp>
#include <Zahlen/Core/ResourceID.hpp>
#include <cstdint>
#include <string_view>

namespace ZHLN {

struct AssetTag {};
using AssetID = ResourceID<AssetTag, 0>;

[[nodiscard]] constexpr auto HashAssetID(std::string_view name) noexcept -> AssetID {
    return AssetID {Hash64(name)};
}

// The cache key for a virtual path. Same hash as HashAssetID, kept as its own
// name because the two are read as different questions ("which asset" vs
// "which file").
constexpr uint64_t HashAssetPath(std::string_view path) noexcept {
    return Hash64(path);
}

} // namespace ZHLN
