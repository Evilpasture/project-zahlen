// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <Zahlen/Core/Arena.hpp>
#include <Zahlen/ECS/Entity.hpp>
#include <ecs/ECS.hpp>
#include <cstddef>
#include <cstdint>
#include <new>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace ZHLN::ECS {

class EntityCommandBuffer {
  public:
    // The optional destroy operation is chosen once by the owning scene.
    // Plain ECS buffers destroy immediately; Engine buffers mark for cleanup.
    using DestroyFn = void (*)(Registry&, Entity);

    // Component payloads are copied into `arenaCapacity` bytes of the buffer's
    // own arena rather than one heap allocation per command: a system that
    // spawns a thousand entities records a thousand components without a
    // thousand allocator calls, and Reset() hands the whole block back at once.
    // The capacity is a hard limit -- an overrun panics in LinearArena rather
    // than falling back to the heap, so a scene that outgrows its buffer says so
    // instead of quietly paying for it every frame.
    static constexpr size_t   DefaultArenaCapacity = 256 * 1024;
    static constexpr uint32_t kTempGeneration      = 0xFFFFFFFFu;

    explicit EntityCommandBuffer(Registry& reg, DestroyFn destroy = nullptr, size_t arenaCapacity = DefaultArenaCapacity):
        _registry(&reg), _destroy(destroy), _arena(arenaCapacity) {
    }
    ~EntityCommandBuffer() {
        Reset();
    }

    EntityCommandBuffer(const EntityCommandBuffer&)                    = delete;
    auto operator=(const EntityCommandBuffer&) -> EntityCommandBuffer& = delete;
    EntityCommandBuffer(EntityCommandBuffer&&)                         = delete;
    auto operator=(EntityCommandBuffer&&) -> EntityCommandBuffer&      = delete;

    [[nodiscard]] auto CreateEntity() -> Entity {
        Entity e = {.index = _tempIndexCounter++, .generation = kTempGeneration};
        _commands.push_back({CommandType::Create, e, nullptr, nullptr, nullptr});
        return e;
    }

    template <typename C1, typename... Cs>
    auto CreateEntity(C1&& c1, Cs&&... cs) -> Entity {
        Entity e = CreateEntity();
        AddComponent(e, std::forward<C1>(c1));
        (AddComponent(e, std::forward<Cs>(cs)), ...);
        return e;
    }

    template <typename T1, typename... Ts>
        requires(std::is_default_constructible_v<T1> && (std::is_default_constructible_v<Ts> && ...))
    auto CreateEntity() -> Entity {
        Entity e = CreateEntity();
        AddComponent<T1>(e);
        (AddComponent<Ts>(e), ...);
        return e;
    }

    void DestroyEntity(Entity e) {
        _commands.push_back({CommandType::Destroy, e, nullptr, nullptr, nullptr});
    }

    template <typename T>
    void AddComponent(Entity e, T&& component) {
        using ComponentType = std::decay_t<T>;

        void* storage = _arena.Allocate(sizeof(ComponentType), alignof(ComponentType));
        ::new (storage) ComponentType(std::forward<T>(component));

        // The destructor runs the component's destructor and nothing else: the
        // storage is the arena's, and one Reset() reclaims every payload at
        // once. Trivially destructible payloads skip the thunk entirely.
        void (*destructor)(void*) = nullptr;
        if constexpr (!std::is_trivially_destructible_v<ComponentType>) {
            destructor = +[](void* ptr) { static_cast<ComponentType*>(ptr)->~ComponentType(); };
        }

        auto applyFn = +[](Registry& reg, Entity target, void* ptr) {
            reg.Add<ComponentType>(target, std::move(*static_cast<ComponentType*>(ptr)));
        };

        _commands.push_back({CommandType::AddComponent, e, storage, destructor, applyFn});
    }

    template <typename C1, typename... Cs>
    void AddComponent(Entity e, C1&& c1, Cs&&... cs) {
        AddComponent(e, std::forward<C1>(c1));
        (AddComponent(e, std::forward<Cs>(cs)), ...);
    }

    template <typename T>
        requires std::is_default_constructible_v<T>
    void AddComponent(Entity e) {
        AddComponent(e, T {});
    }

    template <typename T1, typename T2, typename... Ts>
        requires(std::is_default_constructible_v<T1> && std::is_default_constructible_v<T2> && (std::is_default_constructible_v<Ts> && ...))
    void AddComponent(Entity e) {
        AddComponent<T1>(e);
        AddComponent<T2>(e);
        (AddComponent<Ts>(e), ...);
    }

    template <typename T>
    void RemoveComponent(Entity e) {
        using ComponentType = std::decay_t<T>;
        auto applyFn        = +[](Registry& reg, Entity target, void*) { reg.Remove<ComponentType>(target); };
        _commands.push_back({CommandType::RemoveComponent, e, nullptr, nullptr, applyFn, 0});
    }

    // Raw schema-checked byte commands used across the COM ICommandBuffer seam.
    // Payloads and canonical names are packed into contiguous growable slabs
    // (`_rawBytes` / `_rawNames`) retained across Reset() — zero per-command
    // heap allocations, and large dynamic plugin bursts grow safely without
    // tripping LinearArena's hard panic budget.
    [[nodiscard]] auto AddComponentRaw(
        Entity e, std::string_view typeName, uint32_t size, uint32_t alignment, uint64_t layoutHash, const void* payload
    ) -> bool;
    void RemoveComponentRaw(Entity e, std::string_view typeName);

    [[nodiscard]] auto Targets(const Registry& registry) const noexcept -> bool {
        return _registry == &registry;
    }

    [[nodiscard]] auto Empty() const noexcept -> bool {
        return _commands.empty();
    }

    void Playback();
    void Reset() noexcept;

  private:
    enum class CommandType : uint8_t { Create, Destroy, AddComponent, RemoveComponent, AddComponentRaw, RemoveComponentRaw };

    struct Command {
        CommandType type;
        Entity      entity;
        void*       componentData;
        void (*destructor)(void*);
        void (*applyFn)(Registry&, Entity, void*);
        uint32_t    rawIndex = 0;
    };

    struct RawCommand {
        size_t   nameOffset    = 0;
        uint32_t nameLength    = 0;
        size_t   payloadOffset = 0;
        uint32_t size          = 0;
        uint32_t alignment     = 0;
        uint64_t layoutHash    = 0;
    };

    Registry*               _registry = nullptr;
    DestroyFn               _destroy  = nullptr;
    std::vector<Command>    _commands;
    std::vector<RawCommand> _rawCommands;
    std::string             _rawNames;
    std::vector<std::byte>  _rawBytes;
    LinearArena             _arena;
    uint32_t                _tempIndexCounter = 0;
};

} // namespace ZHLN::ECS
