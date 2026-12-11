// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

// ============================================================================
// ClientReplicator — applies ZHLN.Wire-decoded server state over COM::IEntities.
// No engine-internal ECS or physics dependencies cross this layer.
// ============================================================================

module;
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/ECS/Query.hpp>
#include <Zahlen/Engine/FrameTypes.hpp>
#include <Zahlen/Core/COM/Ref.hpp>
#include <Zahlen/Core/HashMap.hpp>
#include <Zahlen/Core/Profiler.hpp>
#include <Zahlen/Core/String.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/Log.hpp>
#include <Zahlen/Math/Quat.hpp>
#include <Zahlen/Math/Transform.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <algorithm>
#include <cstdint>
#include <expected>
#include <span>

module ZHLN.Network;

namespace ZHLN::Net {

auto ClientReplicator::ApplyInitialObjects(IEntities& entities, std::span<const uint8_t> payload) noexcept
    -> std::expected<void, Error> {
    auto message = DecodeInitialSnapshot(payload);
    if (!message) {
        ZHLN::Log<ZHLN::LogSeverity::Warning>(ZHLN::LogChannel{"Network"}, "Initial snapshot decode failed: {}", message.error().Format());
        return std::unexpected(Error::ReplicationFailed);
    }

    for (const ObjectSnapshot& object : message->objects) {
        const Entity e        = GetOrCreateEntity(entities, object.uid);
        const FVec3  position = object.position;
        const FVec3  scale    = object.size;
        const auto   worldMat = ComposeTransform(position, Quat::Identity(), scale);

        entities.Attach(e, Components::NameComponent {.name = String64("ReplicatedObject")});
        entities.Attach(e, Components::TransformComponent {.position = position, .scale = scale});
        entities.Attach(e, Components::WorldTransformComponent {.world = worldMat, .previous = worldMat});
        entities.Attach(e, IdentityComponent {.serverUID = object.uid, .isLocalOwner = false});
        entities.Attach(
            e, InterpolationComponent {.targetPosition = position, .targetRotation = Quat::Identity()});
    }
    return {};
}

auto ClientReplicator::ApplyPhysicsBatch(IEntities& entities, std::span<const uint8_t> payload) noexcept
    -> std::expected<void, Error> {
    auto message = DecodePhysicsBatch(payload);
    if (!message) {
        ZHLN::Log<ZHLN::LogSeverity::Warning>(ZHLN::LogChannel{"Network"}, "Physics batch decode failed: {}", message.error().Format());
        return std::unexpected(Error::ReplicationFailed);
    }

    for (const PhysicsBodyState& body : message->bodies) {
        if (const auto e = uidToEntityMap.Find(body.uid)) {
            entities.Patch<InterpolationComponent>(*e, [&](InterpolationComponent& interp) {
                interp.targetPosition = body.position;
                interp.targetRotation = body.rotation;
                interp.linearVelocity = body.velocity;
            });
        }
    }
    return {};
}

auto ClientReplicator::GetOrCreateEntity(IEntities& entities, uint64_t uid) -> Entity {
    if (const auto found = uidToEntityMap.Find(uid)) {
        if (entities.IsAlive(*found)) {
            return *found;
        }
    }
    const Entity newEntity = entities.CreateEntity();
    uidToEntityMap.Insert(uid, newEntity);
    return newEntity;
}

void InterpolateReplicated(ReplicationInterpolationQuery query, FrameDt dt) noexcept {
    const float clampedDt = std::max(0.0f, dt.value);
    query.Each([&](
        const IdentityComponent* identity, const InterpolationComponent& interp,
        Components::TransformComponent& trans
    ) {
        if (identity != nullptr && identity->isLocalOwner) {
            return;
        }
        const float t = std::min(1.0f, interp.interpolationSpeed * clampedDt);
        trans.position = Lerp(trans.position, interp.targetPosition, t);
        trans.rotation = Slerp(trans.rotation, interp.targetRotation, t);
    });
}

void Step(IEntities& entities, float dt) noexcept {
    ZHLN::ScopedTimer timer("Network: Interpolation");
    auto query = ReplicationInterpolationQuery::From(entities);
    if (!query.HasValue()) {
        return;
    }
    InterpolateReplicated(query.Value(), FrameDt {dt});
}

} // namespace ZHLN::Net
