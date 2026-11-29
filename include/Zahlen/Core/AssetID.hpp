// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <Zahlen/Core/Hash.hpp>
#include <cstdint>
#include <string_view>

namespace ZHLN {

using AssetID = uint64_t;

// Materials have their own domain and cannot be mixed with mesh or path IDs.
enum class MaterialID : uint64_t { Invalid = 0 };
inline constexpr MaterialID InvalidMaterialID = MaterialID::Invalid;

[[nodiscard]] constexpr auto HashMaterialID(std::string_view name) noexcept -> MaterialID {
    return static_cast<MaterialID>(Hash64(name));
}

// Collision meshes have their own domain and cannot be mixed with render IDs.
enum class CollisionAssetID : uint64_t { Invalid = 0 };
inline constexpr CollisionAssetID InvalidCollisionAssetID = CollisionAssetID::Invalid;

[[nodiscard]] constexpr auto HashCollisionAssetID(std::string_view name) noexcept -> CollisionAssetID {
    return static_cast<CollisionAssetID>(Hash64(name));
}

inline constexpr AssetID InvalidAssetID = 0;

constexpr AssetID HashAssetID(std::string_view name) noexcept {
    return Hash64(name);
}

// The cache key for a virtual path. Same hash as HashAssetID, kept as its own
// name because the two are read as different questions ("which asset" vs
// "which file").
constexpr uint64_t HashAssetPath(std::string_view path) noexcept {
    return Hash64(path);
}

}
