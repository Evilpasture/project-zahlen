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
// IsValid() and no operator bool(). Entity::Null() ({0, 0}, Pack() == 0)
// is the universal null key; live entities always have generation >= 1. Ask
// IEntities::IsAlive(entity) when liveness matters, and pass keys to IEntities
// mutations unconditionally (they are quiet no-ops for null or dead keys).
struct Entity {
    uint32_t index      = 0;
    uint32_t generation = 0;

    [[nodiscard]] static constexpr auto Null() noexcept -> Entity {
        return {};
    }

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
