// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ArticulationContext.hpp"
#include "EngineErrors.hpp"
#include "Hierarchy.hpp"
#include "EngineGlobals.hpp"
#include <Zahlen/Core/Profiler.hpp>
#include <Zahlen/Render/Types.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <core/ErrorCode.hpp>
#include <engine/EngineServices.hpp>
#include <engine/World.hpp>
#include <engine/CameraHistory.hpp>
#include <engine/VisibilityState.hpp>
#include <ecs/ECS.hpp>
#include <ecs/EntityCommandBuffer.hpp>
#include <ecs/EventBus.hpp>
#include <ecs/SystemGraph.hpp>
#include <physics/Physics.hpp>
#include <new>
#include <utility>
#include <vector>

namespace ZHLN {

struct World::Impl {
    std::unique_ptr<PhysicsContext> physicsContext;
    ECS::Registry                   registry;
    ECS::EventBus                   eventBus;

    std::unique_ptr<ECS::EntityCommandBuffer> mainECB;
    std::unique_ptr<ArticulationContext>       articulationContext;

    VisibilityState visibility;
    CameraHistory   cameraHistory;
    CullingStats   cullingStats {};
    int            physicsDrawMode = 0;

    bool joltAcquired = false;
};

auto World::Create(const PhysicsConfig& physicsConfig, const bool deferECBDestroy)
    -> std::expected<std::unique_ptr<World>, ErrorCode> {
    auto instance = std::unique_ptr<World>(new (std::nothrow) World());
    if (!instance) {
        return std::unexpected(WorldInitError::WorldAllocationFailed);
    }

    instance->_impl  = std::make_unique<Impl>();
    auto& impl      = *instance->_impl;

    // One pass per domain struct: the registry reflects the nested types of a
    // class, and the vocabulary is four classes by domain.
    impl.registry.RegisterAllComponentsIn<PhysicsComponents>();
    impl.registry.RegisterAllComponentsIn<RenderComponents>();
    impl.registry.RegisterAllComponentsIn<AudioComponents>();
    impl.registry.RegisterAllComponentsIn<EngineComponents>();

    AcquireJoltRegistration();
    impl.joltAcquired = true;

    impl.physicsContext      = std::make_unique<PhysicsContext>(physicsConfig);
    impl.mainECB             = std::make_unique<ECS::EntityCommandBuffer>(impl.registry, deferECBDestroy ? &MarkPendingDestroy : nullptr);
    impl.articulationContext  = std::make_unique<ArticulationContext>();

    return instance;
}

World::~World() {
    if (_impl == nullptr) {
        return;
    }

    _impl->visibility.Clear();
    _impl->mainECB.reset();

    // A standalone World can still contain physics owners. Release the bulk
    // handles before clearing their components and tearing down Jolt.
    auto& registry = _impl->registry;
    if (!registry.GetEntitiesWith<Components::RagdollComponent>().empty()) {
        std::vector<Physics::RagdollID> ragdolls;
        for (auto& component: registry.GetRawArray<Components::RagdollComponent>()) {
            ragdolls.push_back(std::exchange(component.ragdollID, Physics::RagdollID {}));
        }
        _impl->physicsContext->DestroyRagdolls(ragdolls);
    }
    {
        std::vector<Physics::BodyID> bodies;
        for (auto& component: registry.GetRawArray<Components::StaticBodyComponent>()) {
            bodies.push_back(std::exchange(component.bodyID, Physics::StaticBodyID {}));
        }
        for (auto& component: registry.GetRawArray<Components::KinematicBodyComponent>()) {
            bodies.push_back(std::exchange(component.bodyID, Physics::KinematicBodyID {}));
        }
        for (auto& component: registry.GetRawArray<Components::DynamicBodyComponent>()) {
            bodies.push_back(std::exchange(component.bodyID, Physics::DynamicBodyID {}));
        }
        for (auto& component: registry.GetRawArray<Components::CharacterBodyComponent>()) {
            bodies.push_back(std::exchange(component.bodyID, Physics::CharacterID {}));
        }
        for (auto& component: registry.GetRawArray<Components::SensorComponent>()) {
            bodies.push_back(std::exchange(component.bodyID, Physics::BodyID {}));
        }
        if (!bodies.empty()) {
            _impl->physicsContext->DestroyBodies(bodies);
        }
    }
    registry.Clear();
    _impl->articulationContext.reset();
    _impl->physicsContext.reset();

    if (_impl->joltAcquired) {
        ReleaseJoltRegistration();
    }
}

auto World::GetRegistry() -> ECS::Registry& {
    return _impl->registry;
}
auto World::GetRegistry() const -> const ECS::Registry& {
    return _impl->registry;
}
auto World::GetPhysics() -> PhysicsContext& {
    return *_impl->physicsContext;
}
auto World::GetMainECB() -> ECS::EntityCommandBuffer& {
    return *_impl->mainECB;
}
auto World::GetEventBus() noexcept -> ECS::EventBus& {
    return _impl->eventBus;
}
auto World::GetEventBus() const noexcept -> const ECS::EventBus& {
    return _impl->eventBus;
}

auto World::GetArticulationContext() -> ArticulationContext& {
    return *_impl->articulationContext;
}

auto World::GetCullingStats() noexcept -> CullingStats& {
    return _impl->cullingStats;
}

auto World::GetCullingStats() const noexcept -> const CullingStats& {
    return _impl->cullingStats;
}

auto World::PhysicsDrawMode() const noexcept -> int {
    return _impl->physicsDrawMode;
}

void World::SetPhysicsDrawMode(int mode) noexcept {
    _impl->physicsDrawMode = mode;
}

auto World::VisibilityForServices() noexcept -> VisibilityState& {
    return _impl->visibility;
}

auto World::CameraHistoryForServices() noexcept -> CameraHistory& {
    return _impl->cameraHistory;
}

auto World::CameraHistoryView() const noexcept -> const CameraHistory& {
    return _impl->cameraHistory;
}

auto World::GetVisibleEntities() const noexcept -> std::span<const Entity> {
    return _impl->visibility.Visible();
}
auto World::GetVisibleShadowEntities() const noexcept -> std::span<const Entity> {
    return _impl->visibility.ShadowVisible();
}

auto World::FrozenViewProj() const noexcept -> const Mat4x4& {
    return _impl->visibility.FrozenViewProj();
}

}
