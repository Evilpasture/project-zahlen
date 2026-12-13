// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <compare>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <type_traits>

namespace ZHLN {

// A database primary key, not a pointer: Entity deliberately has no
// IsValid() and no operator bool(). The default key is the null key; ask
// IEntities::IsAlive(entity) when liveness matters, and pass keys to
// IEntities mutations unconditionally (they are quiet no-ops for
// invalid or dead keys).
struct Entity {
    uint32_t index      = 0xFFFFFFFFu;
    uint32_t generation = 0xFFFFFFFFu;

    [[nodiscard]] constexpr auto Pack() const noexcept -> uint64_t {
        return (static_cast<uint64_t>(generation) << 32) | index;
    }

    [[nodiscard]] static constexpr auto Unpack(uint64_t raw) noexcept -> Entity {
        return {.index = static_cast<uint32_t>(raw & 0xFFFFFFFFu), .generation = static_cast<uint32_t>(raw >> 32)};
    }

    constexpr auto operator<=>(const Entity& other) const noexcept = default;
};

struct EntityAliveQuery {
    const void* userdata = nullptr;
    bool (*isAlive)(const void* userdata, Entity entity) noexcept = nullptr;

    [[nodiscard]] auto operator()(Entity entity) const noexcept -> bool {
        return isAlive != nullptr && isAlive(userdata, entity);
    }
};

static_assert(std::is_standard_layout_v<Entity> && std::is_trivially_copyable_v<Entity> && sizeof(Entity) == 8);

} // namespace ZHLN

template <>
struct std::hash<ZHLN::Entity> {
    [[nodiscard]] constexpr auto operator()(ZHLN::Entity entity) const noexcept -> std::size_t {
        return std::hash<uint64_t> {}(entity.Pack());
    }
};
