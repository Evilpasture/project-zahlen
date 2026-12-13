// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/ECS/ScopedEntity.hpp
//
// Move-only RAII owner for an entity whose lifetime matches a C++ object
// (a layer, a tool, a weapon). Mirrors ScopedSystem / ScopedService:
// destruction (or Reset) despawns the entity through IEntities, which is
// a quiet no-op for invalid or already-dead keys, so cleanup needs no
// validity check at the call site. Children parented under the entity in
// Components::HierarchyComponent are swept with it by Despawn.

#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/Core/COM/Ref.hpp>
#include <Zahlen/ECS/Entity.hpp>

#include <utility>

namespace ZHLN {

class ScopedEntity final {
  public:
    ScopedEntity() noexcept = default;

    ScopedEntity(IEntities* entities, Entity entity) noexcept : _entities(entities), _entity(entity) {
    }

    ~ScopedEntity() noexcept {
        Reset();
    }

    ScopedEntity(const ScopedEntity&)            = delete;
    ScopedEntity& operator=(const ScopedEntity&) = delete;

    ScopedEntity(ScopedEntity&& other) noexcept
        : _entities(std::move(other._entities)), _entity(std::exchange(other._entity, Entity {})) {
    }

    ScopedEntity& operator=(ScopedEntity&& other) noexcept {
        if (this != &other) {
            Reset();
            _entities = std::move(other._entities);
            _entity   = std::exchange(other._entity, Entity {});
        }
        return *this;
    }

    void Reset() noexcept {
        if (_entities && _entity != Entity {}) {
            _entities->Despawn(_entity);
        }
        _entity   = {};
        _entities = {};
    }

    [[nodiscard]] auto Get() const noexcept -> Entity {
        return _entity;
    }

    [[nodiscard]] operator Entity() const noexcept {
        return _entity;
    }

    // Hands the entity to the caller without despawning it.
    [[nodiscard]] auto Release() noexcept -> Entity {
        _entities = {};
        return std::exchange(_entity, Entity {});
    }

  private:
    COM::Ref<IEntities> _entities {};
    Entity              _entity {};
};

} // namespace ZHLN
