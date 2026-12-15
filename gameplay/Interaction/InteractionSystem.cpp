// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "InteractionSystem.hpp"
#include "BSPInteraction.hpp"
#include "InteractionComponents.hpp"
#include <CharacterController/CharacterComponents.hpp>
#include <Zahlen/Audio/AudioValues.hpp>
#include <Zahlen/COM/IActionContext.hpp>
#include <Zahlen/COM/IAudioDevice.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/IEventBus.hpp>
#include <Zahlen/COM/ISimulation.hpp>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/Input/Input.hpp>
#include <Zahlen/Math/Angles.hpp>
#include <Zahlen/Math/Quat.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <algorithm>
#include <cmath>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ZHLN::Interaction {
namespace {

void PostBeep(IAudioDevice* audio, float volume, float frequency, float duration) noexcept {
    if (audio != nullptr && audio->Initialized()) {
        audio->PostEvent(
            AudioEvent {
                .type     = AudioEventType::ProceduralBeep,
                .volume   = volume,
                .param1   = frequency,
                .duration = duration,
            }
        );
    }
}

[[nodiscard]] auto FindPlayerEntity(const IEntities& entities) noexcept -> Entity {
    if (const Entity player = entities.UniqueEntity<Character::MovementComponent>(); player != Entity {}) {
        return player;
    }
    if (const Entity motor = entities.UniqueEntity<Components::CharacterMotorComponent>(); motor != Entity {}) {
        return motor;
    }
    if (const Entity tagged = entities.UniqueEntity<Components::PlayerTagComponent>(); tagged != Entity {}) {
        return tagged;
    }
    return Entity {};
}

void TeleportPlayer(IEntities& entities, ISimulation* physics, Entity playerEnt, std::string_view destination, IAudioDevice* audio) {
    if (destination.empty() || physics == nullptr) {
        return;
    }
    const auto* playerPhys = entities.Get<Components::CharacterBodyComponent>(playerEnt);
    if (playerPhys == nullptr || playerPhys->bodyID == Physics::CharacterID {}) {
        return;
    }

    Entity destEnt {};
    for (const Entity e: entities.EntitiesWith<TeleportDestinationComponent>()) {
        const auto* nameComp = entities.Get<Components::NameComponent>(e);
        if (nameComp != nullptr && std::string_view(nameComp->name) == destination) {
            destEnt = e;
            break;
        }
    }
    if (destEnt == Entity {}) {
        return;
    }
    const auto* destTrans = entities.Get<Components::TransformComponent>(destEnt);
    if (destTrans == nullptr) {
        return;
    }

    const FVec3 destPos      = destTrans->position;
    const float groundOffset = physics->CharacterGroundOffset(playerPhys->bodyID);
    const FVec3 center       = destPos + FVec3 {0.0f, groundOffset + 0.05f, 0.0f};
    physics->SetPose(playerPhys->bodyID, center.Cast<double>());
    physics->SetVelocity(playerPhys->bodyID, FVec3 {0.0f, 0.0f, 0.0f});

    if (auto* playerTrans = entities.Get<Components::TransformComponent>(playerEnt)) {
        playerTrans->position = center;
    }

    const FVec3 forward = destTrans->rotation * FVec3::UnitX();
    entities.Patch<Components::CameraComponent>(
        entities.UniqueEntity<Components::MainCameraTagComponent>(), [&](Components::CameraComponent& cc) {
            cc.SetDirection(forward);
        });

    PostBeep(audio, 0.15f, 440.0f, 0.06f);
}

} // namespace

void InteractionSystem::Update(IEntities& entities, UseIntent useIntent, ISimulation* physics, IAudioDevice* audio) {
    const Entity playerEnt = FindPlayerEntity(entities);
    if (playerEnt == Entity {}) {
        return;
    }
    const auto* playerTrans = entities.Get<Components::TransformComponent>(playerEnt);
    if (playerTrans == nullptr) {
        return;
    }

    const FVec3 playerPos           = playerTrans->position;
    const bool  interactJustPressed = useIntent.JustPressed();

    // 1. Trigger volumes (AABB or sphere)
    for (const Entity triggerEnt: entities.EntitiesWith<TriggerComponent>()) {
        auto* trigger = entities.Get<TriggerComponent>(triggerEnt);
        if (trigger == nullptr) {
            continue;
        }
        if ((trigger->flags & TriggerFlags::Active) == TriggerFlags::None) {
            trigger->flags &= ~TriggerFlags::PlayerInside;
            continue;
        }
        const auto* trans = entities.Get<Components::TransformComponent>(triggerEnt);
        if (trans == nullptr) {
            continue;
        }

        const FVec3 triggerPosition = trans->position;
        bool        inside          = false;
        if (trigger->halfExtents.LengthSquared() > 1e-4f) {
            const auto delta = (playerPos - triggerPosition).Abs();
            inside           = delta.x <= trigger->halfExtents.x && delta.y <= trigger->halfExtents.y && delta.z <= trigger->halfExtents.z;
        } else {
            inside = (triggerPosition - playerPos).Length() <= trigger->radius;
        }

        if (inside) {
            const bool newlyEntered = ((trigger->flags & TriggerFlags::PlayerInside) == TriggerFlags::None);
            trigger->flags |= TriggerFlags::PlayerInside;

            if (newlyEntered) {
                const String64     target          = trigger->target;
                const TriggerFlags savedFlags      = trigger->flags;
                const uint32_t     firedTrigger    = FireEntityOutputs(entities, triggerEnt, "OnTrigger", audio);
                const uint32_t     firedStartTouch = FireEntityOutputs(entities, triggerEnt, "OnStartTouch", audio);
                if ((savedFlags & TriggerFlags::Teleports) != TriggerFlags::None) {
                    TeleportPlayer(entities, physics, playerEnt, std::string_view(target), audio);
                } else if (firedTrigger == 0 && firedStartTouch == 0 && !target.empty()) {
                    FireEntityInput(entities, std::string_view(target), "Toggle", "", audio);
                }
                trigger = entities.Get<TriggerComponent>(triggerEnt);
                if (trigger == nullptr) {
                    continue;
                }
                if ((trigger->flags & TriggerFlags::TriggerOnce) != TriggerFlags::None) {
                    trigger->flags &= ~TriggerFlags::Active;
                    trigger->flags |= TriggerFlags::Fired;
                }
            }

            if (interactJustPressed) {
                bool processed = false;

                if (auto* pickup = entities.Get<PickupComponent>(triggerEnt)) {
                    if (entities.Get<ItemBaseComponent>(triggerEnt) != nullptr) {
                        auto* container = entities.Get<ContainerComponent>(playerEnt);
                        if (container == nullptr) {
                            container = entities.Attach(playerEnt, ContainerComponent {});
                        }
                        pickup  = entities.Get<PickupComponent>(triggerEnt);
                        trigger = entities.Get<TriggerComponent>(triggerEnt);
                        if (container != nullptr && pickup != nullptr && trigger != nullptr) {
                            if (container->count < ContainerComponent::MAX_SLOTS) {
                                container->slots[container->count++] = triggerEnt;
                                pickup->isPickedUp                   = 1;

                                // Engine-published Detach releases the physics body via SceneResources.
                                entities.Detach<Components::StaticBodyComponent>(triggerEnt);
                                entities.Detach<Components::KinematicBodyComponent>(triggerEnt);
                                entities.Detach<Components::DynamicBodyComponent>(triggerEnt);
                                entities.Detach<Components::MeshComponent>(triggerEnt);

                                trigger->flags &= ~TriggerFlags::Active;
                                trigger->flags &= ~TriggerFlags::PlayerInside;
                                processed = true;

                                PostBeep(audio, 0.25f, 880.0f, 0.1f);
                            } else {
                                PostBeep(audio, 0.25f, 220.0f, 0.15f);
                            }
                        }
                    }
                }

                if (!processed) {
                    if (const auto* usable = entities.Get<UsableComponent>(triggerEnt); usable != nullptr && usable->scriptHash != 0) {
                        PostBeep(audio, 0.20f, 550.0f, 0.08f);
                    }
                }
            }
        } else if ((trigger->flags & TriggerFlags::PlayerInside) != TriggerFlags::None) {
            FireEntityOutputs(entities, triggerEnt, "OnEndTouch", audio);
            if (auto* refreshed = entities.Get<TriggerComponent>(triggerEnt)) {
                refreshed->flags &= ~TriggerFlags::PlayerInside;
            }
        }
    }

    // 2. Door proximity & use interaction
    for (const Entity doorEnt: entities.EntitiesWith<DoorComponent>()) {
        auto*       door  = entities.Get<DoorComponent>(doorEnt);
        const auto* trans = entities.Get<Components::TransformComponent>(doorEnt);
        if (door == nullptr || trans == nullptr) {
            continue;
        }
        if ((trans->position - playerPos).Length() <= 2.5f) {
            if ((door->flags & DoorFlags::TouchOpens) != DoorFlags::None && door->state == DoorState::Closed) {
                FireEntityInput(entities, doorEnt, "Open", "", audio);
                door = entities.Get<DoorComponent>(doorEnt);
                if (door == nullptr)
                    continue;
            }
            if (interactJustPressed && (door->flags & DoorFlags::UseOpens) != DoorFlags::None) {
                if ((door->flags & DoorFlags::Locked) != DoorFlags::None) {
                    PostBeep(audio, 0.20f, 300.0f, 0.10f);
                } else {
                    const std::string_view action = ((door->flags & DoorFlags::Toggle) != DoorFlags::None) ? "Toggle" : "Open";
                    FireEntityInput(entities, doorEnt, action, "", audio);
                    PostBeep(audio, 0.25f, 600.0f, 0.08f);
                }
            }
        }
    }

    // 3. Button proximity & use interaction
    for (const Entity buttonEnt: entities.EntitiesWith<ButtonComponent>()) {
        auto*       button = entities.Get<ButtonComponent>(buttonEnt);
        const auto* trans  = entities.Get<Components::TransformComponent>(buttonEnt);
        if (button == nullptr || trans == nullptr) {
            continue;
        }
        if ((trans->position - playerPos).Length() <= 2.5f) {
            if ((button->flags & ButtonFlags::TouchActivates) != ButtonFlags::None && button->state == ButtonState::Off) {
                FireEntityInput(entities, buttonEnt, "Press", "", audio);
                button = entities.Get<ButtonComponent>(buttonEnt);
                if (button == nullptr)
                    continue;
            }
            if (interactJustPressed && (button->flags & ButtonFlags::UseActivates) != ButtonFlags::None) {
                if ((button->flags & ButtonFlags::Locked) != ButtonFlags::None) {
                    PostBeep(audio, 0.20f, 250.0f, 0.10f);
                } else {
                    FireEntityInput(entities, buttonEnt, "Press", "", audio);
                    PostBeep(audio, 0.25f, 700.0f, 0.08f);
                }
            }
        }
    }
}

// --- Signature-driven movement ----------------------------------------------

namespace {

void DispatchEntityOutputEvents(
    IEntities& entities, std::span<const EntityOutputEvent> outputs, IAudioDevice* audio
) {
    for (const EntityOutputEvent& output: outputs) {
        FireEntityOutputs(entities, output.entity, std::string_view(output.event), audio);
        if (!output.input.empty() && !output.target.empty()) {
            FireEntityInput(
                entities, std::string_view(output.target), std::string_view(output.input), "", audio);
        }
    }
}

void DrainEntityOutputEvents(IEngine& engine) {
    auto* entities = engine.Entities();
    auto* events   = engine.Events();
    if (entities == nullptr || events == nullptr) {
        return;
    }
    const auto committed = events->Read<EntityOutputEvent>();
    if (!committed.HasValue()) {
        return;
    }
    DispatchEntityOutputEvents(*entities, committed.Value(), engine.Audio());
}

void SyncKinematicPoses(IEntities& entities, ISimulation* physics) {
    if (physics == nullptr) {
        return;
    }
    if (auto doors = DoorMovementQuery::From(entities); doors.HasValue()) {
        doors.Value().Each([&](
            const DoorComponent&, const Components::TransformComponent& trans,
            const Components::KinematicBodyComponent* body
        ) {
            if (body != nullptr && body->bodyID != Physics::KinematicBodyID {}) {
                physics->SetPose(body->bodyID, trans.position.Cast<double>(), trans.rotation);
            }
        });
    }
    if (auto buttons = ButtonMovementQuery::From(entities); buttons.HasValue()) {
        buttons.Value().Each([&](
            const ButtonComponent& button, const Components::TransformComponent& trans,
            const Components::KinematicBodyComponent* body
        ) {
            if ((button.flags & ButtonFlags::DontMove) != ButtonFlags::None) {
                return;
            }
            if (body != nullptr && body->bodyID != Physics::KinematicBodyID {}) {
                physics->SetPose(body->bodyID, trans.position.Cast<double>(), trans.rotation);
            }
        });
    }
}

template <typename Emit>
void AdvanceDoorsImpl(DoorMovementQuery doors, float dt, ISimulation* physics, Emit&& emit) {
    if (!std::isfinite(dt) || dt <= 0.0f) {
        return;
    }

    doors.EachWithEntity([&](
        Entity e, DoorComponent& door, Components::TransformComponent& trans,
        const Components::KinematicBodyComponent* body
    ) {
        switch (door.state) {
            case DoorState::Opening: {
                door.progress += dt * door.speed;
                if (door.progress >= 1.0f) {
                    door.progress  = 1.0f;
                    door.state     = DoorState::Open;
                    door.waitTimer = door.wait;
                    emit(EntityOutputEvent {.entity = e, .event = String64("OnOpen")});
                    emit(EntityOutputEvent {
                        .entity = e,
                        .event  = String64("OnFullyOpen"),
                        .target = door.target,
                        .input  = String64("Open"),
                    });
                }
                break;
            }
            case DoorState::Open: {
                if (door.wait >= 0.0f && (door.flags & DoorFlags::Toggle) == DoorFlags::None) {
                    door.waitTimer -= dt;
                    if (door.waitTimer <= 0.0f) {
                        door.state = DoorState::Closing;
                        emit(EntityOutputEvent {.entity = e, .event = String64("OnStartClosing")});
                    }
                }
                break;
            }
            case DoorState::Closing: {
                door.progress -= dt * door.speed;
                if (door.progress <= 0.0f) {
                    door.progress = 0.0f;
                    door.state    = DoorState::Closed;
                    emit(EntityOutputEvent {.entity = e, .event = String64("OnClose")});
                    emit(EntityOutputEvent {.entity = e, .event = String64("OnFullyClosed")});
                }
                break;
            }
            case DoorState::Closed:
                break;
        }

        if ((door.flags & DoorFlags::Rotating) != DoorFlags::None) {
            trans.rotation = Slerp(door.closedRotation, door.openRotation, door.progress);
        } else {
            trans.position = door.closedPosition + (door.openPosition - door.closedPosition) * door.progress;
        }

        if (physics != nullptr && body != nullptr && body->bodyID != Physics::KinematicBodyID {}) {
            physics->SetPose(body->bodyID, trans.position.Cast<double>(), trans.rotation);
        }
    });
}

template <typename Emit>
void AdvanceButtonsImpl(ButtonMovementQuery buttons, float dt, ISimulation* physics, Emit&& emit) {
    if (!std::isfinite(dt) || dt <= 0.0f) {
        return;
    }

    buttons.EachWithEntity([&](
        Entity e, ButtonComponent& button, Components::TransformComponent& trans,
        const Components::KinematicBodyComponent* body
    ) {
        switch (button.state) {
            case ButtonState::MovingIn: {
                button.progress += dt * button.speed;
                if (button.progress >= 1.0f) {
                    button.progress  = 1.0f;
                    button.state     = ButtonState::Pressed;
                    button.waitTimer = button.wait;
                    emit(EntityOutputEvent {.entity = e, .event = String64("OnIn")});
                }
                break;
            }
            case ButtonState::Pressed: {
                if (button.wait >= 0.0f && (button.flags & ButtonFlags::Toggle) == ButtonFlags::None) {
                    button.waitTimer -= dt;
                    if (button.waitTimer <= 0.0f) {
                        button.state = ((button.flags & ButtonFlags::DontMove) != ButtonFlags::None)
                                           ? ButtonState::Off
                                           : ButtonState::MovingOut;
                        if (button.state == ButtonState::Off) {
                            button.progress = 0.0f;
                            emit(EntityOutputEvent {.entity = e, .event = String64("OnOut")});
                        }
                    }
                }
                break;
            }
            case ButtonState::MovingOut: {
                button.progress -= dt * button.speed;
                if (button.progress <= 0.0f) {
                    button.progress = 0.0f;
                    button.state    = ButtonState::Off;
                    emit(EntityOutputEvent {.entity = e, .event = String64("OnOut")});
                }
                break;
            }
            case ButtonState::Off:
                break;
        }

        if ((button.flags & ButtonFlags::DontMove) == ButtonFlags::None) {
            trans.position = button.unpressedPosition +
                             (button.pressedPosition - button.unpressedPosition) * button.progress;
            if (physics != nullptr && body != nullptr && body->bodyID != Physics::KinematicBodyID {}) {
                physics->SetPose(body->bodyID, trans.position.Cast<double>(), trans.rotation);
            }
        }
    });
}

} // namespace

void AdvanceDoors(DoorMovementQuery doors, FrameDt dt, EventWriter<EntityOutputEvent> outputs) {
    AdvanceDoorsImpl(doors, dt.value, nullptr, [&](const EntityOutputEvent& output) {
        (void)outputs.Publish(output);
    });
}

void AdvanceButtons(ButtonMovementQuery buttons, FrameDt dt, EventWriter<EntityOutputEvent> outputs) {
    AdvanceButtonsImpl(buttons, dt.value, nullptr, [&](const EntityOutputEvent& output) {
        (void)outputs.Publish(output);
    });
}

void DoorMovementSystem::Update(IEntities& entities, float dt, ISimulation* physics, IAudioDevice* audio) {
    auto query = DoorMovementQuery::From(entities);
    if (!query.HasValue()) {
        return;
    }
    std::vector<EntityOutputEvent> outputs {};
    AdvanceDoorsImpl(query.Value(), dt, physics, [&](const EntityOutputEvent& output) {
        outputs.push_back(output);
    });
    DispatchEntityOutputEvents(entities, outputs, audio);
}

void ButtonMovementSystem::Update(IEntities& entities, float dt, ISimulation* physics, IAudioDevice* audio) {
    auto query = ButtonMovementQuery::From(entities);
    if (!query.HasValue()) {
        return;
    }
    std::vector<EntityOutputEvent> outputs {};
    AdvanceButtonsImpl(query.Value(), dt, physics, [&](const EntityOutputEvent& output) {
        outputs.push_back(output);
    });
    DispatchEntityOutputEvents(entities, outputs, audio);
}

void Step(IEngine& engine, float dt, bool& wasUseDown) {
    // Door and button movement are Update-graph systems registered in
    // Layer::Start. This host step drains their committed output events, runs
    // the dynamic I/O / proximity pass, and synchronizes kinematic poses.
    (void)dt;
    DrainEntityOutputEvents(engine);

    auto* entities = engine.Entities();
    if (!entities) {
        return;
    }
    auto* physics = engine.Simulation();
    auto* audio   = engine.Audio();
    auto* actions = engine.Actions();

    const bool use = actions ? actions->Read<Input>().use : false;
    InteractionSystem::Update(*entities, UseIntent {.use = use, .wasUseDown = wasUseDown}, physics, audio);
    wasUseDown = use;

    SyncKinematicPoses(*entities, physics);
}

auto Layer::Start(IEngine& engine) -> COM::Result<void> {
    _doorSystem.Reset();
    _buttonSystem.Reset();
    _wasUseDown = false;

    if (auto* actions = engine.Actions(); actions != nullptr && !actions->HasActionMap(Input::kActionMap)) {
        actions->ConfigureMap<Input>();
    }

    auto* scheduler = engine.Scheduler();
    if (scheduler == nullptr) {
        return COM::Error::SubsystemFailure;
    }

    auto doors = AddSystem<&AdvanceDoors>(*scheduler, System::Stage::Update);
    if (!doors.has_value()) {
        return COM::Error::SubsystemFailure;
    }
    _doorSystem = std::move(doors.value());

    auto buttons = AddSystem<&AdvanceButtons>(*scheduler, System::Stage::Update);
    if (!buttons.has_value()) {
        _doorSystem.Reset();
        return COM::Error::SubsystemFailure;
    }
    _buttonSystem = std::move(buttons.value());
    return COM::Success;
}

void Layer::Reset() noexcept {
    _doorSystem.Reset();
    _buttonSystem.Reset();
    _wasUseDown = false;
}

} // namespace ZHLN::Interaction
