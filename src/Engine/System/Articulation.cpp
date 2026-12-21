// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Articulation.hpp"
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <ECS/ECS.hpp>
#include <ECS/EntityCommandBuffer.hpp>
#include <Physics/Physics.hpp>
#include <span>
#include <vector>

namespace ZHLN {

void ArticulationSystem::Update(
    ECS::Query<Components::RagdollComponent&, const Components::CharacterBodyComponent, const Components::SkeletalMeshComponent,
               Components::TransformComponent&, const Components::RagdollHitReactionCommand, const Components::RagdollImpulseCommand>
        query,
    ECS::EntityCommandBuffer& ecb, ECS::ResMut<PhysicsContext> physics, ECS::ResMut<PoseUploadQueue> poseUploads, FrameDt frameDt
) {
    auto&       pc = *physics;
    const float dt = frameDt.value;

    auto                entities = query.Entities<Components::RagdollComponent>();
    auto                ragdolls = query.Raw<Components::RagdollComponent>();
    std::vector<Mat4x4> skinningMatrices;

    for (size_t i = 0; i < entities.size(); ++i) {
        const Entity                  e       = entities[i];
        Components::RagdollComponent& ragComp = ragdolls[i];
        const auto                    phys    = query.Get<Components::CharacterBodyComponent>(e);

        if (ragComp.ragdollID == Physics::RagdollID {}) {
            continue;
        }

        const uint32_t offset        = ragComp.jointOffset; // GPU upload destination only
        const uint32_t count         = ragComp.jointCount;
        const auto     jointCountOpt = pc.RagdollJointCount(ragComp.ragdollID);
        if (!jointCountOpt || *jointCountOpt < count) {
            continue;
        }

        if (auto hitCmd = query.Get<Components::RagdollHitReactionCommand>(e)) {
            if (pc.ApplyRagdollHitReaction(ragComp.ragdollID, hitCmd->jointIndex, hitCmd->weight, hitCmd->decayRate)) {
                ragComp.state = RagdollState::PartialBlend;
            }
            ecb.RemoveComponent<Components::RagdollHitReactionCommand>(e);
        }

        if (auto impulseCmd = query.Get<Components::RagdollImpulseCommand>(e)) {
            pc.AddRagdollImpulse(ragComp.ragdollID, impulseCmd->jointIndex, impulseCmd->impulse);
            ecb.RemoveComponent<Components::RagdollImpulseCommand>(e);
        }

        const auto hasActiveBlend = pc.DecayRagdollArticulation(ragComp.ragdollID, dt);
        if (!hasActiveBlend) {
            continue;
        }

        if (*hasActiveBlend && ragComp.state == RagdollState::Inactive) {
            ragComp.state = RagdollState::PartialBlend;
        } else if (!*hasActiveBlend && ragComp.state == RagdollState::PartialBlend) {
            ragComp.state = RagdollState::Inactive;
        }

        if (ragComp.state == RagdollState::Inactive && ragComp.prevState == RagdollState::Inactive) {
            continue;
        }

        Physics::RagdollStepParams stepParams {
            .handle            = ragComp.ragdollID,
            .jointCount        = count,
            .kinematicPose     = poseUploads->KinematicPose(offset),
            .driveMotors       = (ragComp.state == RagdollState::Kinematic || ragComp.state == RagdollState::PartialBlend),
            .readPose          = (ragComp.state != RagdollState::Inactive),
            .forceDynamicBlend = (ragComp.state == RagdollState::Dynamic),
        };

        if (phys && phys->bodyID != Physics::CharacterID {}) {
            if (const auto bodyPos = pc.BodyPosition(phys->bodyID)) {
                stepParams.rootPosition = *bodyPos;
            }
        }

        if (ragComp.state != ragComp.prevState) {
            if (ragComp.state == RagdollState::Dynamic || ragComp.state == RagdollState::Kinematic || ragComp.state == RagdollState::PartialBlend) {
                if (!ragComp.isAddedToPhysics) {
                    stepParams.activateIfInactive = true;
                    if (phys && phys->bodyID != Physics::CharacterID {}) {
                        stepParams.initialVelocity = pc.CharacterVelocity(phys->bodyID);
                    }
                }
            } else if (ragComp.state == RagdollState::Inactive && ragComp.isAddedToPhysics) {
                stepParams.removeFromPhysics = true;
            }
        }

        const auto stepResult = pc.StepRagdollArticulation(stepParams, skinningMatrices);
        if (stepParams.activateIfInactive && stepResult.activated) {
            ragComp.isAddedToPhysics = true;
        } else if (stepParams.removeFromPhysics && stepResult.removed) {
            ragComp.isAddedToPhysics = false;
        }

        if (ragComp.state != ragComp.prevState && (!stepParams.activateIfInactive || stepResult.activated) &&
            (!stepParams.removeFromPhysics || stepResult.removed)) {
            ragComp.prevState = ragComp.state;
        }

        if (stepResult.hasPose && skinningMatrices.size() >= count) {
            const auto allSkinnedEntities = query.Entities<Components::SkeletalMeshComponent>();
            for (const Entity childEnt: allSkinnedEntities) {
                auto skelMesh = query.Get<Components::SkeletalMeshComponent>(childEnt);
                if (skelMesh && skelMesh->jointOffset == offset) {
                    if (auto trans = query.Get<Components::TransformComponent>(childEnt)) {
                        trans->position = {
                            static_cast<float>(stepResult.actualRootPos.x), static_cast<float>(stepResult.actualRootPos.y),
                            static_cast<float>(stepResult.actualRootPos.z)
                        };
                        trans->rotation = {0.0f, 0.0f, 0.0f, 1.0f};
                    }
                }
            }

            poseUploads->Push(offset, std::span {skinningMatrices.data(), static_cast<size_t>(count)});
        }
    }
}

} // namespace ZHLN
