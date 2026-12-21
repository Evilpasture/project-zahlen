// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// clang-format off
#include <Jolt/Jolt.h>
// clang-format on
#include <Jolt/Core/Reference.h>
#include <Jolt/Math/Vec3.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Ragdoll/Ragdoll.h>
#include <Jolt/Skeleton/Skeleton.h>
#include <Threading/Mutex.hpp>
#include <Physics/Physics.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include <Zahlen/Physics/IDs.hpp>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace ZHLN::Physics {

// Per-ragdoll CPU articulation state, sized to the ragdoll's skeleton and
// owned under RagdollManager::mutex. Released alongside the Jolt instance on
// DestroyRagdolls and Shutdown. GPU palette indexing remains owned by the
// renderer (JointRangeAllocator).
struct RagdollJointState {
    std::vector<float>  blendWeights;
    std::vector<float>  blendDecay;
    std::vector<Mat4x4> inverseBindMatrices;
    std::vector<Mat4x4> bindModelMatrices;
};

struct RagdollSlot {
    JPH::Ref<JPH::Ragdoll> instance   = nullptr;
    RagdollJointState      joints     = {};
    uint32_t               generation = 1;
    bool                   active     = false;
};

// Isolated manager for articulated `JPH::Ragdoll` instances and their CPU
// articulation state. Guarded by its own private mutex so driving ragdoll
// motors, reading/blending poses, or applying joint impulses never blocks
// rigid-body queries or transform buffer readers. All operations hold `mutex`
// internally; no raw `JPH::Ragdoll&` or `RagdollJointState*` borrow escapes.
// `slots` and `freeSlots` are a free list and its backing store: private, so
// the two only ever move under `mutex` inside this class.
class alignas(64) RagdollManager {
  public:
    void Shutdown() noexcept;

    [[nodiscard]] auto CreateSkeletalRagdoll(
        JPH::PhysicsSystem& joltSystem, JPH::Ref<JPH::Skeleton> skeleton, std::span<const RagdollPartParams> parts,
        std::span<const Mat4x4> inverseBindMatrices = {}
    ) -> RagdollID;

    void DestroyRagdolls(std::span<const RagdollID> handles) noexcept;

    [[nodiscard]] auto RagdollJointCount(RagdollID handle) const noexcept -> std::optional<uint32_t>;
    auto               ApplyHitReaction(RagdollID handle, uint32_t jointIndex, float weight, float decayRate) noexcept -> bool;
    [[nodiscard]] auto DecayArticulation(RagdollID handle, float dt) noexcept -> std::optional<bool>;
    [[nodiscard]] auto StepArticulation(const RagdollStepParams& params, std::vector<Mat4x4>& outSkinningMatrices) -> RagdollStepResult;
    void               AddRagdollImpulse(RagdollID handle, uint32_t jointIndex, JPH::Vec3Arg impulse, JPH::BodyInterface& bodyInterface) noexcept;

  private:
    [[nodiscard]] auto FindSlotUnlocked(RagdollID handle) noexcept -> RagdollSlot*;
    [[nodiscard]] auto FindSlotUnlocked(RagdollID handle) const noexcept -> const RagdollSlot*;

    mutable ZHLN::Mutex      mutex {};
    std::vector<RagdollSlot> slots;
    std::vector<uint32_t>    freeSlots;
};

} // namespace ZHLN::Physics
