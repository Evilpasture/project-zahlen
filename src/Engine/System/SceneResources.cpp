// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include <Audio/Audio.hpp>
#include <Engine/SceneResources.hpp>
#include <Engine/World.hpp>
#include <Physics/Physics.hpp>
// clang-format off
#include <Jolt/Jolt.h>
// clang-format on
#include <Jolt/Skeleton/Skeleton.h>
#include <Render/Context.hpp>
#include <Zahlen/Render/SkeletalAnimation.hpp>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace ZHLN::SceneResources {

void Release(PhysicsContext& physics, Components::StaticBodyComponent& component) {
    if (const auto id = std::exchange(component.bodyID, Physics::StaticBodyID {}); id != Physics::StaticBodyID {}) {
        physics.DestroyBody(id);
    }
}

void Release(PhysicsContext& physics, Components::KinematicBodyComponent& component) {
    if (const auto id = std::exchange(component.bodyID, Physics::KinematicBodyID {}); id != Physics::KinematicBodyID {}) {
        physics.DestroyBody(id);
    }
}

void Release(PhysicsContext& physics, Components::DynamicBodyComponent& component) {
    if (const auto id = std::exchange(component.bodyID, Physics::DynamicBodyID {}); id != Physics::DynamicBodyID {}) {
        physics.DestroyBody(id);
    }
}

void Release(PhysicsContext& physics, Components::CharacterBodyComponent& component) {
    if (const auto id = std::exchange(component.bodyID, Physics::CharacterID {}); id != Physics::CharacterID {}) {
        physics.DestroyBody(id);
    }
}

void Release(PhysicsContext& physics, Components::SensorComponent& component) {
    if (const auto id = std::exchange(component.bodyID, Physics::BodyID {}); id != Physics::BodyID {}) {
        physics.DestroyBody(id);
    }
}

void Release(PhysicsContext& physics, Components::RagdollComponent& component) {
    component.isAddedToPhysics = false;
    if (const auto id = std::exchange(component.ragdollID, Physics::RagdollID {}); id != Physics::RagdollID {}) {
        physics.DestroyRagdoll(id);
    }
}

void Release(World& world, Components::StaticBodyComponent& component) {
    Release(world.GetPhysics(), component);
}

void Release(World& world, Components::KinematicBodyComponent& component) {
    Release(world.GetPhysics(), component);
}

void Release(World& world, Components::DynamicBodyComponent& component) {
    Release(world.GetPhysics(), component);
}

void Release(World& world, Components::CharacterBodyComponent& component) {
    Release(world.GetPhysics(), component);
}

void Release(World& world, Components::SensorComponent& component) {
    Release(world.GetPhysics(), component);
}

void Release(World& world, Components::RagdollComponent& component) {
    // Guard on Invalid so repeated retirement (e.g. SceneCleanup followed by
    // Registry::Clear) is a guaranteed no-op. DestroyRagdoll releases both the
    // Jolt ragdoll and its per-ragdoll CPU articulation state in RagdollManager.
    Release(world.GetPhysics(), component);
}

bool AttachRagdoll(
    Entity rootEntity, ECS::Registry& reg, PhysicsContext& pc, const Skeleton& skeleton,
    std::span<const Physics::RagdollPartParams> authoredParts, uint32_t jointOffset
) {
    // Validate once at the authoring boundary. Per-ragdoll CPU state is
    // sized from the skeleton itself inside RagdollManager; GPU palette budget
    // is owned by the renderer.
    if (skeleton.joints.empty() || authoredParts.empty()) {
        return false;
    }
    for (const auto& joint: skeleton.joints) {
        if (joint.parentIndex < -1 || joint.parentIndex >= static_cast<int32_t>(skeleton.joints.size())) {
            return false;
        }
    }
    for (const auto& part: authoredParts) {
        if (part.jointIndex >= skeleton.joints.size() || part.parentJointIndex < -1 ||
            part.parentJointIndex >= static_cast<int32_t>(skeleton.joints.size())) {
            return false;
        }
    }

    JPH::Ref<JPH::Skeleton> joltSkel = new JPH::Skeleton();
    std::vector<Mat4x4>     inverseBindMatrices;
    inverseBindMatrices.reserve(skeleton.joints.size());
    for (const auto& joint: skeleton.joints) {
        const std::string parentName = (joint.parentIndex >= 0) ? skeleton.joints[static_cast<size_t>(joint.parentIndex)].name.c_str() : "";
        joltSkel->AddJoint(joint.name.c_str(), parentName);
        inverseBindMatrices.push_back(joint.inverseBindMatrix);
    }
    joltSkel->CalculateParentJointIndices();

    const auto ragdollID = pc.CreateSkeletalRagdoll(joltSkel, authoredParts, inverseBindMatrices);
    if (ragdollID == Physics::RagdollID {}) {
        return false;
    }

    Attach(
        pc, reg, rootEntity,
        Components::RagdollComponent {
            .ragdollID        = ragdollID,
            .state            = RagdollState::Inactive,
            .prevState        = RagdollState::Inactive,
            .jointOffset      = jointOffset,
            .jointCount       = static_cast<uint32_t>(skeleton.joints.size()),
            .isAddedToPhysics = false,
        }
    );
    return true;
}

void Release(Engine& engine, Components::StaticBodyComponent& component) {
    Release(engine.GetWorld(), component);
}

void Release(Engine& engine, Components::KinematicBodyComponent& component) {
    Release(engine.GetWorld(), component);
}

void Release(Engine& engine, Components::DynamicBodyComponent& component) {
    Release(engine.GetWorld(), component);
}

void Release(Engine& engine, Components::CharacterBodyComponent& component) {
    Release(engine.GetWorld(), component);
}

void Release(Engine& engine, Components::SensorComponent& component) {
    Release(engine.GetWorld(), component);
}

void Release(Engine& engine, Components::RagdollComponent& component) {
    Release(engine.GetWorld(), component);
}

void Release(AudioContext& audio, Components::AudioSourceComponent& component) {
    if (const auto id = std::exchange(component.voiceID, VoiceID {}); id != VoiceID {}) {
        audio.StopVoice(id, component.fadeOut);
    }
}

void Release(Engine& engine, Components::AudioSourceComponent& component) {
    Release(engine.Audio(), component);
}

namespace {
template <typename Buffers, typename Fn>
constexpr void ForEachMeshBuffer(Buffers&& buffers, Fn&& fn) noexcept {
    fn(buffers.positions);
    fn(buffers.tangentFrames);
    fn(buffers.surfaces);
    fn(buffers.skin);
    fn(buffers.indices);
    fn(buffers.meshlets);
    fn(buffers.meshletVertices);
    fn(buffers.meshletTriangles);
}
} // namespace

void Retain(Engine& engine, const Components::MeshComponent& component) noexcept {
    auto& render = engine.Render();
    ForEachMeshBuffer(component.buffers, [&render](BufferID id) noexcept {
        if (id.IsValid()) {
            render.RetainBuffer(id);
        }
    });
    if (component.materialAsset.IsValid()) {
        render.RetainGPUMaterial(component.materialAsset);
    }
}

void Release(Engine& engine, Components::MeshComponent& component) {
    auto& render = engine.Render();
    ForEachMeshBuffer(component.buffers, [&render](BufferID& id) noexcept {
        if (const auto released = std::exchange(id, BufferID {}); released.IsValid()) {
            render.DestroyBuffer(released);
        }
    });
    if (const auto mat = std::exchange(component.materialAsset, MaterialID {}); mat.IsValid()) {
        render.UnregisterGPUMaterial(mat);
    }
}

void Retain(Engine& engine, const Components::SkeletalMeshComponent& component) noexcept {
    auto& render = engine.Render();
    if (component.jointCount > 0) {
        (void)render.RetainJoints(component.jointOffset);
    }
    if (component.skinnedScratch.IsValid()) {
        render.RetainBuffer(component.skinnedScratch);
    }
}

void Release(Engine& engine, Components::SkeletalMeshComponent& component) {
    if (component.jointCount > 0) {
        engine.Render().FreeJoints(component.jointOffset, component.jointCount);
        component.jointOffset = 0;
        component.jointCount  = 0;
    }
    if (const auto scratch = std::exchange(component.skinnedScratch, BufferID {}); scratch != BufferID {}) {
        engine.Render().DestroyBuffer(scratch);
    }
    component.scratchVertexCount = 0;
}

} // namespace ZHLN::SceneResources
