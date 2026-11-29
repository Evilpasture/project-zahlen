// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "AtomicBuffer.hpp"
#include "BodyTable.hpp"
#include "CommandMailbox.hpp"
#include "TransformBuffer.hpp"
#include "Zahlen/Threading/Sync.hpp"
// clang-format off
#include <Jolt/Jolt.h>
// clang-format on
#include <Jolt/Core/Array.h>
#include <Jolt/Core/JobSystem.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Constraints/Constraint.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Zahlen/Physics/PhysicsIDs.hpp>
#include <Zahlen/Threading/Mutex.hpp>
#include <atomic>
#include <physics/Physics.hpp>
#include <cstddef>
#include <cstdint>
#include <span>
#include <type_traits>

namespace ZHLN::Physics {

struct CharacterManager;

struct WorldStateHeader {
    static constexpr uint64_t ZHLN    = 0x5A484C4E;
    static constexpr uint32_t Version = 3;
    const uint64_t            magic   = ZHLN;
    const uint32_t            version = Version;
    uint32_t                  bodyCount {};
    uint32_t                  slotCapacity {};
    double                    worldTime {};
};

inline constexpr std::size_t CACHE_LINE        = 64;
inline constexpr uint32_t    kContactFlagSensor = 1u << 0;

struct alignas(128) RawContactRecord {
    BodyID      body1;
    BodyID      body2;
    JPH::Real   px, py, pz;
    float       nx, ny, nz;
    float       impulse;
    ContactType type;
    uint32_t    flags;

    float    slidingSpeed;
    float    rvx, rvy, rvz;
    uint32_t mat1, mat2;
    uint32_t sub1, sub2;
};

static_assert(sizeof(RawContactRecord) == 128, "RawContactRecord must be exactly 128 bytes for L1/L2 cache isolation!");
static_assert(std::is_trivially_default_constructible_v<RawContactRecord> && std::is_trivially_copyable_v<RawContactRecord>);

struct MaterialData {
    uint32_t id;
    float    friction;
    float    restitution;
};

static_assert(std::is_trivially_default_constructible_v<MaterialData> && std::is_trivially_copyable_v<MaterialData>);

struct PhysicsWorld {
    // Must remain at offset 0 for Scripting's `ViewComposer::Build(&world, ...)` ABI.
    mutable BufferSync sync {};

    alignas(64) JPH::PhysicsSystem* system        = nullptr;
    JPH::BodyInterface*             bodyInterface = nullptr;
    JPH::JobSystem*                 jobSystem     = nullptr;
    JPH::TempAllocator*             tempAllocator = nullptr;
    uint32_t                        maxJoltBodies = 0;
    double                          time          = 0.0;

    alignas(64) std::atomic<bool>      isStepping {false};
    std::atomic<uint32_t>              stepGate {0};

    static constexpr uint32_t kStepGateSteppingBit = 0x80000000u;

    [[nodiscard]] auto EnterIdleJoltMutation() noexcept -> bool {
        uint32_t cur = stepGate.load(std::memory_order::relaxed);
        while ((cur & kStepGateSteppingBit) == 0u) {
            if (stepGate.compare_exchange_weak(cur, cur + 1u, std::memory_order::acquire, std::memory_order::relaxed)) {
                return true;
            }
        }
        return false;
    }

    void LeaveIdleJoltMutation() noexcept {
        stepGate.fetch_sub(1u, std::memory_order::release);
    }

    void BeginSteppingGate() noexcept {
        stepGate.fetch_or(kStepGateSteppingBit, std::memory_order::acq_rel);
        while ((stepGate.load(std::memory_order::acquire) & ~kStepGateSteppingBit) != 0u) {
        }
        isStepping.store(true, std::memory_order::release);
    }

    void EndSteppingGate() noexcept {
        isStepping.store(false, std::memory_order::release);
        stepGate.fetch_and(~kStepGateSteppingBit, std::memory_order::release);
    }

    BodyTable       bodyTable {};
    TransformBuffer transforms {};
    CommandMailbox  mailbox {};

    alignas(64) JPH::Array<RawContactRecord> contactBuffer;
    std::atomic<size_t>                  contactCount {0};
    size_t                               contactCapacity = 0;

    alignas(64) mutable ZHLN::Mutex materialMutex {};
    JPH::Array<MaterialData>        materials;
    size_t                          materialCount    = 0;
    size_t                          materialCapacity = 0;
    uint32_t                        nextMaterialID   = 1;

    alignas(64) mutable ZHLN::Mutex constraintMutex {};
    JPH::Array<JPH::Constraint*>    constraints;
    AtomicBuffer<uint32_t>          constraintGenerations;
    JPH::Array<SlotState>              constraintStates;
    JPH::Array<uint32_t>               freeConstraintSlots;
    size_t                             constraintCapacity  = 0;
    size_t                             freeConstraintCount = 0;

    void Init(uint32_t inMaxBodies, JPH::PhysicsSystem* inSystem, JPH::JobSystem* inJobSystem, JPH::TempAllocator* inTempAlloc);
    void Shutdown();

    void               RegisterMaterial(uint32_t id, float friction, float restitution);
    [[nodiscard]] auto ResolveMaterial(uint32_t id) const -> MaterialData;
    // Fingerprint upsert: identical (friction, restitution) reuses one dense
    // id; new combinations take the next free id (0 stays the default
    // material). The wire API only ever calls this, so fingerprint ids never
    // collide with explicit RegisterMaterial callers.
    [[nodiscard]] auto GetOrRegisterMaterial(float friction, float restitution) -> uint32_t;

    [[nodiscard]] auto AllocateConstraintID() -> ConstraintID;
    void               RemoveConstraintSlot(uint32_t slot) noexcept;

    void ProcessCommands(std::span<Command> commands, CharacterManager& characters, TransformFrame& backFrame);
    void Synchronize(
        const JPH::PhysicsSystem*               inSystem,
        std::span<JPH::CharacterVirtual* const> activeCharacters,
        TransformFrame&                         backFrame
    ) noexcept;

    [[nodiscard]] auto SaveState() const -> JPH::Array<std::byte>;
    [[nodiscard]] auto LoadState(const uint8_t* data, size_t size) -> bool;
};

static_assert(std::is_standard_layout_v<PhysicsWorld>);
static_assert(offsetof(PhysicsWorld, sync) == 0);

// One overload per constraint struct: the parameter type IS the kind.
auto CreateNativeConstraint(JPH::Body* b1, JPH::Body* b2, const FixedConstraint& p) -> JPH::Constraint*;
auto CreateNativeConstraint(JPH::Body* b1, JPH::Body* b2, const PointConstraint& p) -> JPH::Constraint*;
auto CreateNativeConstraint(JPH::Body* b1, JPH::Body* b2, const DistanceConstraint& p) -> JPH::Constraint*;
auto CreateNativeConstraint(JPH::Body* b1, JPH::Body* b2, const HingeConstraint& p) -> JPH::Constraint*;
auto CreateNativeConstraint(JPH::Body* b1, JPH::Body* b2, const SliderConstraint& p) -> JPH::Constraint*;
auto CreateNativeConstraint(JPH::Body* b1, JPH::Body* b2, const ConeConstraint& p) -> JPH::Constraint*;

} // namespace ZHLN::Physics
