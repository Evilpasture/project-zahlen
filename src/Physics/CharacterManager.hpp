// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "AtomicBuffer.hpp"
#include "CommandMailbox.hpp"
// clang-format off
#include <Jolt/Jolt.h>
// clang-format on
#include <Jolt/Core/Array.h>
#include <Jolt/Core/Reference.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Math/Vec3.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Collision/Shape/Shape.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Zahlen/Physics/IDs.hpp>
#include <Zahlen/Threading/TaskSystem.hpp>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>

namespace ZHLN::Physics {

struct World;
class CharacterListener;

// Pre-allocated manager for `JPH::CharacterVirtual` instances. Ground offsets
// are cached once at creation so gameplay queries never touch Jolt shapes, and
// desired/post-step velocities live in fixed-capacity atomic slots so pre-step
// gameplay hooks (`PushProps`, steering) read/write without taking a world lock.
//
// `instances` and `activeCharacters` have to agree -- the active list holds pointers
// into the owning array -- so they stay private and move together inside Add/Remove.
class CharacterManager {
  public:
    void Init(uint32_t maxBodies, World* world);
    void Shutdown() noexcept;

    void InitReservedSlot(BodyID handle, float groundOffset) noexcept;

    auto MaterializeCharacter(const CreateCharacterPayload& p, const JPH::ShapeRefC& shape, JPH::PhysicsSystem& physicsSystem) -> JPH::CharacterVirtual*;
    void DestroyCharacterSlot(uint32_t slot) noexcept;

    [[nodiscard]] auto RecordDesiredVelocity(BodyID handle, JPH::Vec3Arg velocity) noexcept -> bool;
    void               ApplyVelocityCommand(BodyID handle, JPH::Vec3Arg velocity) noexcept;
    [[nodiscard]] auto ApplyPositionCommand(BodyID handle, JPH::RVec3Arg position) noexcept -> bool;

    [[nodiscard]] auto GetVelocity(BodyID handle) const noexcept -> JPH::Vec3;
    [[nodiscard]] auto GetGroundOffset(BodyID handle) const noexcept -> float;

    [[nodiscard]] auto ActiveSpan() const noexcept -> std::span<JPH::CharacterVirtual* const> {
        return std::span<JPH::CharacterVirtual* const>(activeCharacters.data(), activeCharacters.size());
    }

    void UpdateCharacters(float deltaTime, JPH::PhysicsSystem& physicsSystem, JPH::TempAllocator& mainTempAllocator);

  private:
    size_t                                      slotCapacity = 0;
    JPH::Array<JPH::Ref<JPH::CharacterVirtual>> instances;
    JPH::Array<JPH::CharacterVirtual*>          activeCharacters;
    AtomicBuffer<uint32_t>                      generations;
    JPH::Array<float>                           groundOffsets;
    AtomicBuffer<float>                         velX;
    AtomicBuffer<float>                         velY;
    AtomicBuffer<float>                         velZ;

    std::unique_ptr<CharacterListener>                                                                     listener;
    std::array<std::unique_ptr<JPH::TempAllocatorImplWithMallocFallback>, TaskSystem::MaxParallelForChunks> tempAllocators {};
};

} // namespace ZHLN::Physics
