// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "CharacterManager.hpp"
#include "World.hpp"
#include <Core/EngineLog.hpp>
// clang-format off
#include <Jolt/Jolt.h>
// clang-format on
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyLockMulti.h>
#include <Jolt/Physics/Constraints/HingeConstraint.h>
#include <Jolt/Physics/Constraints/SliderConstraint.h>
#include <array>
#include <Physics/Physics.hpp>

namespace ZHLN::Physics {

void World::ProcessCommands(std::span<Command> commands, CharacterManager& characters, TransformFrame& backFrame) {
    if (commands.empty()) {
        return;
    }

    auto& bt = bodyTable;

    for (const auto& cmd: commands) {
        switch (cmd.type) {
            case CommandType::CreateRigidBody: {
                const auto& c = cmd.payload.createRigid;
                if (!bt.HoldsSlot(c.bodyID)) {
                    break;
                }

                const JPH::RVec3 pos(c.px, c.py, c.pz);
                const JPH::Quat  rot(c.rx, c.ry, c.rz, c.rw);

                JPH::BodyID id(c.precreatedBodyID);
                if (id.IsInvalid()) {
                    const MaterialData        mat = ResolveMaterial(c.materialID);
                    JPH::BodyCreationSettings settings(cmd.shape, pos, rot, c.motion, static_cast<JPH::ObjectLayer>(c.layer));
                    settings.mUserData                     = c.bodyID.Pack();
                    settings.mFriction                     = mat.friction;
                    settings.mRestitution                  = mat.restitution;
                    settings.mIsSensor                     = c.isSensor;
                    settings.mCollideKinematicVsNonDynamic = c.collideKinematicVsNonDynamic;

                    if (c.motion == JPH::EMotionType::Dynamic) {
                        settings.mAllowSleeping  = true;
                        settings.mMotionQuality  = JPH::EMotionQuality::LinearCast;
                        settings.mLinearVelocity = JPH::Vec3(c.vx, c.vy, c.vz);
                    }

                    id = bodyInterface->CreateAndAddBody(
                        settings, (c.motion == JPH::EMotionType::Static) ? JPH::EActivation::DontActivate : c.activation
                    );
                }

                // Publication owns the dense index, both directions of the dense map, the
                // whole dense entry, the slot's Jolt ID/material/sensor flag, the Jolt index
                // entry and the pending -> live transition.
                const uint32_t dense = bt.PublishRigid(c.bodyID, id, c.materialID, c.category, c.mask, c.isSensor);
                if (dense == BodyTable::kNoDense) {
                    break;
                }

                backFrame.WriteInitialPose(dense, pos, rot, 0u);
                break;
            }

            case CommandType::CreateCharacter: {
                const auto& c = cmd.payload.createChar;
                if (!bt.HoldsSlot(c.bodyID)) {
                    break;
                }

                auto* character = characters.MaterializeCharacter(c, cmd.shape, *system);

                const uint32_t dense = bt.PublishCharacter(c.bodyID, c.category, c.mask);
                if (dense == BodyTable::kNoDense) {
                    break;
                }

                const uint8_t charFlags =
                    (character->GetGroundState() == JPH::CharacterVirtual::EGroundState::OnGround) ? kCharacterFlagOnGround : 0u;
                backFrame.WriteInitialPose(dense, JPH::RVec3(c.px, c.py, c.pz), JPH::Quat::sIdentity(), charFlags);
                break;
            }

            case CommandType::DestroyBody: {
                if (!bt.HoldsSlot(cmd.payload.bodyID)) {
                    break;
                }

                // The slot's own Jolt ID is authoritative here, not the dense entry: a
                // precreated body records its ID at reserve time, before any dense entry is
                // bound, and this command must still destroy its slot.
                const JPH::BodyID bodyID = bt.JoltBodyOf(cmd.payload.bodyID);
                if (bodyID.IsInvalid()) {
                    characters.DestroyCharacterSlot(cmd.payload.bodyID.index);
                    bt.RemoveDenseAndReleaseSlot(cmd.payload.bodyID, backFrame);
                    break;
                }

                // Drop the index entry first, so a concurrent reader stops resolving a body
                // that Jolt is about to recycle.
                bt.ForgetJoltBody(bodyID);
                bodyInterface->RemoveBody(bodyID);
                bodyInterface->DestroyBody(bodyID);
                bt.RemoveDenseAndReleaseSlot(cmd.payload.bodyID, backFrame);
                break;
            }

            case CommandType::SetCollisionFilter: {
                const auto& c = cmd.payload.setFilter;
                bt.SetFilter(c.bodyID, c.category, c.mask);
                break;
            }

            case CommandType::SetLinearVelocity: {
                const auto&       c  = cmd.payload.setVelocity;
                const JPH::BodyID id = GetBodyID(*this, c.bodyID);
                if (!id.IsInvalid()) {
                    bodyInterface->ActivateBody(id);
                    bodyInterface->SetLinearVelocity(id, {c.vx, c.vy, c.vz});
                }
                break;
            }

            case CommandType::SetCharacterVelocity: {
                const auto& c = cmd.payload.setVelocity;
                characters.ApplyVelocityCommand(c.bodyID, JPH::Vec3(c.vx, c.vy, c.vz));
                break;
            }

            case CommandType::SetCharacterPosition: {
                const auto&      c       = cmd.payload.setPosition;
                const JPH::RVec3 pos(c.px, c.py, c.pz);
                const bool       applied = characters.ApplyPositionCommand(c.bodyID, pos);
                if (applied && bt.HoldsSlot(c.bodyID) && bt.State(c.bodyID) == SlotState::Character) {
                    const uint32_t dense = bt.DenseOf(c.bodyID);
                    if (dense != BodyTable::kNoDense) {
                        backFrame.WriteTeleportPosition(dense, pos);
                    }
                }
                break;
            }

            case CommandType::SetKinematicPose: {
                const auto&       c  = cmd.payload.setKinematicPose;
                const JPH::BodyID id = GetBodyID(*this, c.bodyID);
                if (!id.IsInvalid() && bodyInterface->GetMotionType(id) != JPH::EMotionType::Static) {
                    const JPH::RVec3 pos(c.px, c.py, c.pz);
                    const JPH::Quat  rot(c.rx, c.ry, c.rz, c.rw);
                    bodyInterface->SetPositionAndRotationWhenChanged(id, pos, rot, JPH::EActivation::Activate);
                    const uint32_t dense = bt.DenseOf(c.bodyID);
                    if (dense != BodyTable::kNoDense) {
                        backFrame.WriteTeleportPose(dense, pos, rot);
                    }
                }
                break;
            }

            case CommandType::AddImpulse: {
                const auto&       c  = cmd.payload.setVelocity;
                const JPH::BodyID id = GetBodyID(*this, c.bodyID);
                if (!id.IsInvalid()) {
                    bodyInterface->AddImpulse(id, {c.vx, c.vy, c.vz});
                    bodyInterface->ActivateBody(id);
                }
                break;
            }

            case CommandType::CreateConstraint: {
                const auto&       c   = cmd.payload.createConstraint;
                const JPH::BodyID id1 = GetBodyID(*this, c.b1);
                const JPH::BodyID id2 = GetBodyID(*this, c.b2);
                if (id1.IsInvalid() || id2.IsInvalid() || id1 == id2) {
                    break;
                }

                const std::array<JPH::BodyID, 2> lockIDs {id1, id2};
                JPH::Constraint*                 joltConstraint = nullptr;
                {
                    JPH::BodyLockMultiWrite lock(system->GetBodyLockInterface(), lockIDs.data(), 2);
                    JPH::Body*              b1 = lock.GetBody(0);
                    JPH::Body*              b2 = lock.GetBody(1);
                    if (b1 != nullptr && b2 != nullptr) {
                        joltConstraint = std::visit(
                            [&](const auto& params) -> JPH::Constraint* {
                                return CreateNativeConstraint(b1, b2, params);
                            },
                            c.params
                        );
                    }
                }
                if (joltConstraint != nullptr) {
                    joltConstraint->AddRef();
                    system->AddConstraint(joltConstraint);

                    const uint32_t slot    = c.constraintID.index;
                    constraints[slot]      = joltConstraint;
                    constraintStates[slot] = SlotState::Alive;
                }
                break;
            }

            case CommandType::SetConstraintTarget: {
                const auto&    c    = cmd.payload.setConstraintTarget;
                const uint32_t slot = c.targetConstraintID.index;
                if (slot < constraintCapacity && constraintGenerations[slot].load(std::memory_order::relaxed) == c.targetConstraintID.generation) {
                    JPH::Constraint* constraint = constraints[slot];
                    if (constraint != nullptr) {
                        switch (constraint->GetSubType()) {
                            case JPH::EConstraintSubType::Hinge: {
                                auto* hinge = static_cast<JPH::HingeConstraint*>(constraint);
                                hinge->SetMotorState(JPH::EMotorState::Position);
                                hinge->SetTargetAngle(c.targetValue);
                                break;
                            }
                            case JPH::EConstraintSubType::Slider: {
                                auto* slider = static_cast<JPH::SliderConstraint*>(constraint);
                                slider->SetMotorState(JPH::EMotorState::Position);
                                slider->SetTargetPosition(c.targetValue);
                                break;
                            }
                            default:
                                break;
                        }
                    }
                }
                break;
            }
        }
    }
}

} // namespace ZHLN::Physics
