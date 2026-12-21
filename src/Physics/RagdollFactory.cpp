// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "RagdollManager.hpp"
#include "MathConversions.hpp"
// clang-format off
#include <Jolt/Jolt.h>
// clang-format on
#include <Jolt/Physics/Constraints/SwingTwistConstraint.h>
#include <Jolt/Physics/Ragdoll/Ragdoll.h>
#include <Jolt/Skeleton/SkeletonPose.h>
#include <Threading/Mutex.hpp>
#include <Physics/Physics.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include <Zahlen/Math/Quat.hpp>
#include <Zahlen/Math/Transform.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <algorithm>
#include <utility>

namespace ZHLN::Physics {

auto RagdollManager::FindSlotUnlocked(RagdollID handle) noexcept -> RagdollSlot* {
    if (!handle) {
        return nullptr;
    }
    const auto     raw   = RagdollTag::Raw(handle);
    const auto     index = static_cast<uint32_t>(raw);
    const uint32_t gen   = static_cast<uint32_t>(raw >> 32);
    if (index >= slots.size()) {
        return nullptr;
    }
    auto& slot = slots[index];
    return (slot.generation == gen && slot.instance != nullptr) ? &slot : nullptr;
}

auto RagdollManager::FindSlotUnlocked(RagdollID handle) const noexcept -> const RagdollSlot* {
    if (!handle) {
        return nullptr;
    }
    const auto     raw   = RagdollTag::Raw(handle);
    const auto     index = static_cast<uint32_t>(raw);
    const uint32_t gen   = static_cast<uint32_t>(raw >> 32);
    if (index >= slots.size()) {
        return nullptr;
    }
    const auto& slot = slots[index];
    return (slot.generation == gen && slot.instance != nullptr) ? &slot : nullptr;
}

void RagdollManager::Shutdown() noexcept {
    ZHLN::MutexGuard guard(mutex);
    for (auto& slot: slots) {
        if (slot.instance != nullptr) {
            if (slot.active) {
                slot.instance->RemoveFromPhysicsSystem();
                slot.active = false;
            }
            slot.instance = nullptr;
        }
        slot.joints = {};
    }
    slots.clear();
    freeSlots.clear();
}

auto RagdollManager::CreateSkeletalRagdoll(
    JPH::PhysicsSystem& joltSystem, JPH::Ref<JPH::Skeleton> skeleton, std::span<const RagdollPartParams> parts,
    std::span<const Mat4x4> inverseBindMatrices
) -> RagdollID {
    if (skeleton == nullptr || skeleton->GetJointCount() <= 0) {
        return {};
    }
    const auto jointCount = static_cast<size_t>(skeleton->GetJointCount());
    if (!inverseBindMatrices.empty() && inverseBindMatrices.size() != jointCount) {
        return {};
    }
    for (const auto& part: parts) {
        if (part.jointIndex >= jointCount) {
            return {};
        }
    }

    JPH::Ref<JPH::RagdollSettings> settings = new JPH::RagdollSettings();
    settings->mSkeleton                     = skeleton;
    settings->mParts.resize(jointCount);

    for (const auto& part: parts) {
        const uint32_t jointIdx = part.jointIndex;

        settings->mParts[jointIdx].SetShape(part.shape);
        settings->mParts[jointIdx].mOverrideMassProperties       = JPH::EOverrideMassProperties::CalculateInertia;
        settings->mParts[jointIdx].mMassPropertiesOverride.mMass = part.mass;
        settings->mParts[jointIdx].mMotionType                   = JPH::EMotionType::Dynamic;
        settings->mParts[jointIdx].mObjectLayer                  = static_cast<JPH::ObjectLayer>(Layers::ID::MOVING);
        settings->mParts[jointIdx].mPosition                     = ToJoltPosition(part.position);
        settings->mParts[jointIdx].mRotation                     = part.rotation;

        if (part.parentJointIndex >= 0) {
            JPH::SwingTwistConstraintSettings twistSettings;
            twistSettings.mSpace               = JPH::EConstraintSpace::LocalToBodyCOM;
            twistSettings.mPosition1           = twistSettings.mPosition2 = JPH::RVec3::sZero();
            twistSettings.mTwistAxis1          = twistSettings.mTwistAxis2 = ToJoltVector(part.twistAxis);
            twistSettings.mPlaneAxis1          = twistSettings.mPlaneAxis2 = ToJoltVector(part.planeNormal);
            twistSettings.mNormalHalfConeAngle = part.coneAngle;
            twistSettings.mPlaneHalfConeAngle  = part.coneAngle;
            twistSettings.mTwistMinAngle       = part.twistMin;
            twistSettings.mTwistMaxAngle       = part.twistMax;

            if (part.enableMotors) {
                twistSettings.mSwingMotorSettings.mSpringSettings.mFrequency = 8.0f;
                twistSettings.mSwingMotorSettings.mSpringSettings.mDamping   = 1.0f;
                twistSettings.mSwingMotorSettings.SetTorqueLimit(part.maxMotorForce);

                twistSettings.mTwistMotorSettings.mSpringSettings.mFrequency = 8.0f;
                twistSettings.mTwistMotorSettings.mSpringSettings.mDamping   = 1.0f;
                twistSettings.mTwistMotorSettings.SetTorqueLimit(part.maxMotorForce);
            }

            settings->mParts[jointIdx].mToParent = new JPH::SwingTwistConstraintSettings(twistSettings);
        }
    }

    for (size_t i = 1; i < jointCount; ++i) {
        const int parentIdx = skeleton->GetJoint(static_cast<int>(i)).mParentJointIndex;
        if (parentIdx >= 0 && settings->mParts[i].GetShape() != nullptr && settings->mParts[i].mToParent == nullptr) {
            auto* twist                 = new JPH::SwingTwistConstraintSettings();
            twist->mSpace               = JPH::EConstraintSpace::LocalToBodyCOM;
            twist->mPosition1           = twist->mPosition2 = JPH::RVec3::sZero();
            twist->mNormalHalfConeAngle = 0.0f;
            twist->mPlaneHalfConeAngle  = 0.0f;
            twist->mTwistMinAngle       = 0.0f;
            twist->mTwistMaxAngle       = 0.0f;

            settings->mParts[i].mToParent = twist;
        }
    }

    settings->DisableParentChildCollisions();
    settings->CalculateBodyIndexToConstraintIndex();
    settings->CalculateConstraintIndexToBodyIdxPair();
    settings->Stabilize();

    // Precompute bind-pose model matrices once at creation instead of inverting
    // every joint's inverse bind matrix each frame.
    RagdollJointState jointState;
    jointState.blendWeights.assign(jointCount, 0.0f);
    jointState.blendDecay.assign(jointCount, 0.0f);
    if (!inverseBindMatrices.empty()) {
        jointState.inverseBindMatrices.assign(inverseBindMatrices.begin(), inverseBindMatrices.end());
    } else {
        jointState.inverseBindMatrices.assign(jointCount, Mat4x4::Identity());
    }
    jointState.bindModelMatrices.resize(jointCount, Mat4x4::Identity());
    for (size_t j = 0; j < jointCount; ++j) {
        const auto local     = Inverse(jointState.inverseBindMatrices[j]);
        const int  parentIdx = skeleton->GetJoint(static_cast<int>(j)).mParentJointIndex;
        if (parentIdx >= 0 && static_cast<size_t>(parentIdx) < j) {
            jointState.bindModelMatrices[j] = jointState.bindModelMatrices[static_cast<size_t>(parentIdx)] * local;
        } else {
            jointState.bindModelMatrices[j] = local;
        }
    }

    ZHLN::MutexGuard       guard(mutex);
    JPH::Ref<JPH::Ragdoll> createdRagdoll {settings->CreateRagdoll(0, 0, &joltSystem)};
    if (createdRagdoll == nullptr) {
        return {};
    }

    uint32_t index = 0;
    if (freeSlots.empty()) {
        freeSlots.reserve(slots.size() + 1);
        index = static_cast<uint32_t>(slots.size());
        slots.emplace_back();
    } else {
        index = freeSlots.back();
        freeSlots.pop_back();
    }

    auto& slot    = slots[index];
    slot.instance = std::move(createdRagdoll);
    slot.joints   = std::move(jointState);
    slot.active   = false;
    return RagdollID {(static_cast<uint64_t>(slot.generation) << 32) | index};
}

void RagdollManager::DestroyRagdolls(std::span<const RagdollID> handles) noexcept {
    if (handles.empty()) {
        return;
    }
    ZHLN::MutexGuard guard(mutex);
    for (const auto handle: handles) {
        auto* slot = FindSlotUnlocked(handle);
        if (slot == nullptr) {
            continue;
        }
        if (slot->active) {
            slot->instance->RemoveFromPhysicsSystem();
            slot->active = false;
        }
        slot->instance = nullptr;
        slot->joints   = {};
        if (++slot->generation == 0u) {
            slot->generation = 1u;
        }
        freeSlots.push_back(static_cast<uint32_t>(RagdollTag::Raw(handle)));
    }
}

auto RagdollManager::RagdollJointCount(RagdollID handle) const noexcept -> std::optional<uint32_t> {
    ZHLN::MutexGuard guard(mutex);
    const auto*      slot = FindSlotUnlocked(handle);
    if (slot == nullptr) {
        return std::nullopt;
    }
    return static_cast<uint32_t>(slot->joints.blendWeights.size());
}

auto RagdollManager::ApplyHitReaction(RagdollID handle, uint32_t jointIndex, float weight, float decayRate) noexcept -> bool {
    ZHLN::MutexGuard guard(mutex);
    auto*            slot = FindSlotUnlocked(handle);
    if (slot == nullptr || jointIndex >= slot->joints.blendWeights.size()) {
        return false;
    }
    slot->joints.blendWeights[jointIndex] = std::clamp(weight, 0.0f, 1.0f);
    slot->joints.blendDecay[jointIndex]   = std::max(0.0f, decayRate);
    return true;
}

auto RagdollManager::DecayArticulation(RagdollID handle, float dt) noexcept -> std::optional<bool> {
    ZHLN::MutexGuard guard(mutex);
    auto*            slot = FindSlotUnlocked(handle);
    if (slot == nullptr) {
        return std::nullopt;
    }
    bool         hasActiveBlend = false;
    const size_t count          = slot->joints.blendWeights.size();
    for (size_t j = 0; j < count; ++j) {
        const float decay = slot->joints.blendDecay[j];
        if (decay > 0.0f) {
            slot->joints.blendWeights[j] = std::max(0.0f, slot->joints.blendWeights[j] - decay * dt);
            if (slot->joints.blendWeights[j] <= 0.0f) {
                slot->joints.blendDecay[j] = 0.0f;
            }
        }
        if (slot->joints.blendWeights[j] > 0.001f) {
            hasActiveBlend = true;
        }
    }
    return hasActiveBlend;
}

auto RagdollManager::StepArticulation(const RagdollStepParams& params, std::vector<Mat4x4>& outSkinningMatrices) -> RagdollStepResult {
    RagdollStepResult result {};
    if (params.jointCount == 0) {
        return result;
    }

    ZHLN::MutexGuard guard(mutex);
    auto*            slot = FindSlotUnlocked(params.handle);
    if (slot == nullptr || slot->joints.blendWeights.size() < params.jointCount) {
        return result;
    }

    const auto           count = static_cast<size_t>(params.jointCount);
    const JPH::Skeleton* skel  = slot->instance->GetRagdollSettings()->GetSkeleton();

    JPH::SkeletonPose animPose;
    animPose.SetSkeleton(skel);
    animPose.SetRootOffset(ToJoltPosition(params.rootPosition));

    std::vector<Mat4x4> modelJoints(count, Mat4x4::Identity());
    std::copy_n(slot->joints.bindModelMatrices.data(), count, modelJoints.data());
    if (!params.kinematicPose.empty()) {
        const size_t overrideCount = std::min(count, params.kinematicPose.size());
        std::copy_n(params.kinematicPose.data(), overrideCount, modelJoints.data());
    }

    for (size_t j = 0; j < count; ++j) {
        animPose.GetJointMatrices()[j] = ToJoltMatrix(modelJoints[j]);
    }
    animPose.CalculateJointStates();

    if (params.activateIfInactive) {
        if (!slot->active) {
            slot->instance->AddToPhysicsSystem(JPH::EActivation::Activate);
            slot->active = true;
        }
        slot->instance->SetPose(animPose);
        slot->instance->SetLinearAndAngularVelocity(ToJoltVector(params.initialVelocity), JPH::Vec3::sZero());
        result.activated = true;
    } else if (params.removeFromPhysics) {
        if (slot->active) {
            slot->instance->RemoveFromPhysicsSystem();
            slot->active = false;
        }
        result.removed = true;
    }

    if (params.driveMotors && slot->active) {
        slot->instance->Activate();
        slot->instance->DriveToPoseUsingMotors(animPose);
    }

    if (params.readPose && slot->active) {
        JPH::Array<JPH::Mat44> physicalWorldJoints(count, JPH::Mat44::sIdentity());
        auto                   actualRootOffset = JPH::RVec3::sZero();
        slot->instance->GetPose(actualRootOffset, physicalWorldJoints.data());

        result.hasPose       = true;
        result.actualRootPos = FromJoltPosition(actualRootOffset);

        const FVec3 rootPosition {
            static_cast<float>(result.actualRootPos.x), static_cast<float>(result.actualRootPos.y),
            static_cast<float>(result.actualRootPos.z)
        };
        const auto invRoot = CreateTranslation(-rootPosition);

        outSkinningMatrices.resize(count);
        for (size_t j = 0; j < count; ++j) {
            const auto& ibm       = slot->joints.inverseBindMatrices[j];
            const auto  physModel = invRoot * FromJoltMatrix(physicalWorldJoints[j]);
            const auto& animModel = modelJoints[j];

            const float blendWeight = params.forceDynamicBlend ? 1.0f : slot->joints.blendWeights[j];
            if (blendWeight <= 0.001f) {
                outSkinningMatrices[j] = animModel * ibm;
            } else if (blendWeight >= 0.999f) {
                outSkinningMatrices[j] = physModel * ibm;
            } else {
                const auto animTRS      = DecomposeTransform(animModel);
                const auto physTRS      = DecomposeTransform(physModel);
                const auto tBlended     = Lerp(animTRS.translation, physTRS.translation, blendWeight);
                const auto rBlended     = Slerp(animTRS.rotation, physTRS.rotation, blendWeight);
                const auto sBlended     = Lerp(animTRS.scale, physTRS.scale, blendWeight);
                const auto blendedModel = ComposeTransform(tBlended, rBlended, sBlended);
                outSkinningMatrices[j]  = blendedModel * ibm;
            }
        }
    }

    return result;
}

void RagdollManager::AddRagdollImpulse(RagdollID handle, uint32_t jointIndex, JPH::Vec3Arg impulse, JPH::BodyInterface& bodyInterface) noexcept {
    ZHLN::MutexGuard guard(mutex);
    auto*            slot = FindSlotUnlocked(handle);
    if (slot == nullptr || !slot->active || jointIndex >= slot->instance->GetBodyCount()) {
        return;
    }
    const JPH::BodyID bodyID = slot->instance->GetBodyID(static_cast<int>(jointIndex));
    if (!bodyID.IsInvalid()) {
        bodyInterface.AddImpulse(bodyID, impulse);
        bodyInterface.ActivateBody(bodyID);
    }
}

} // namespace ZHLN::Physics
