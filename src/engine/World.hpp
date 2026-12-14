// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Zahlen/Math/Camera.hpp>
#include <Zahlen/Core/Optional.hpp>
#include <Zahlen/Common.h>
#include <Zahlen/Config.hpp>
#include <Zahlen/ECS/Entity.hpp>
#include <core/Error.hpp>
#include <expected>
#include <memory>
#include <span>

namespace ZHLN {
namespace COM {
class LogicWorld;
}

class VisibilityState;
class CameraHistory;
class PhysicsContext;
class ArticulationContext;
struct CullingStats;

namespace ECS {
class Registry;
template <typename Services>
class SystemGraph;
class EntityCommandBuffer;
class EventBus;
}

class World {
  public:
    // Engine-owned Worlds opt into marking ECB destruction for scene cleanup;
    // standalone data-only Worlds retain immediate ECB playback by default.
    static auto Create(const PhysicsConfig& physicsConfig, bool deferECBDestroy = false)
        -> std::expected<std::unique_ptr<World>, ErrorCode>;

    ~World();

    World(const World&)                    = delete;
    auto operator=(const World&) -> World& = delete;

    auto GetPhysics() -> PhysicsContext&;
    // No camera accessor here. The main camera is a component on the entity
    // carrying MainCameraTagComponent. Engine callers resolve it through the
    // entity capability; scheduled systems declare the components they read.

    auto GetMainECB() -> ECS::EntityCommandBuffer&;
    auto GetEventBus() noexcept -> ECS::EventBus&;
    [[nodiscard]] auto GetEventBus() const noexcept -> const ECS::EventBus&;
    // No GetInput() here. The World does not own or use input -- it only ever
    // held the router so callers could reach it through the World, which is the
    // backdoor this header used to be. The router lives in EngineImpl and is
    // reached only as InputReader/InputHaptics/InputActions.

    auto GetArticulationContext() -> ArticulationContext&;
    [[nodiscard]] auto PhysicsDrawMode() const noexcept -> int;
    void SetPhysicsDrawMode(int mode) noexcept;

    // Read-only views onto the engine-owned visibility lists. No container type
    // crosses this boundary, and no caller can clear or resize engine state.
    [[nodiscard]] auto GetVisibleEntities() const noexcept -> std::span<const Entity>;
    [[nodiscard]] auto GetVisibleShadowEntities() const noexcept -> std::span<const Entity>;
    [[nodiscard]] auto FrozenViewProj() const noexcept -> const Mat4x4&;

  private:
    // Engine is the only owner of the render services, and the only code that
    // needs the *writable* producer. These are deliberately not public: a
    // caller gets a std::span<const Entity>, never a container to mutate.
    friend class Engine;
    friend class COM::LogicWorld;
    auto GetRegistry() -> ECS::Registry&;
    [[nodiscard]] auto GetRegistry() const -> const ECS::Registry&;
    auto GetCullingStats() noexcept -> CullingStats&;
    [[nodiscard]] auto GetCullingStats() const noexcept -> const CullingStats&;
    auto VisibilityForServices() noexcept -> VisibilityState&;
    auto CameraHistoryForServices() noexcept -> CameraHistory&;

  public:
    // Read-only view of the renderer's per-camera frame history.
    [[nodiscard]] auto CameraHistoryView() const noexcept -> const CameraHistory&;

    World() = default;

    struct Impl;
    std::unique_ptr<Impl> _impl;
};

}
