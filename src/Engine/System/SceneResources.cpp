// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include <Audio/Audio.hpp>
#include <Engine/ArticulationContext.hpp>
#include <Engine/SceneResources.hpp>
#include <Engine/World.hpp>
#include <Physics/Physics.hpp>
#include <Render/Context.hpp>
#include <span>
#include <utility>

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
    // Drop per-ragdoll CPU state before releasing the physics ragdoll; guard on
    // Invalid so repeated retirement (e.g. SceneCleanup followed by Registry::Clear)
    // is a guaranteed no-op.
    component.isAddedToPhysics = false;
    if (const auto id = std::exchange(component.ragdollID, Physics::RagdollID {}); id != Physics::RagdollID {}) {
        world.GetArticulationContext().RemoveJointState(id);
        world.GetPhysics().DestroyRagdoll(id);
    }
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
