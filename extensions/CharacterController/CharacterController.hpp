// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "CharacterComponents.hpp"
#include <Zahlen/COM/ScopedService.hpp>
#include <Zahlen/ECS/ScopedSystem.hpp>
#include <Zahlen/ECS/Systems.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/Input/Input.hpp>

namespace ZHLN {
struct IEngine;
struct IEntities;
struct IActionReader;
struct ISimulation;
} // namespace ZHLN

namespace ZHLN::Character {

// Host policy only. The engine owns fixed-step gravity, integration, character
// velocity commits, grounded readback, and render interpolation. Do not combine
// this driver and NativeCharacterController on the same entity/world.
struct ControllerComponent {
    float gravity      = 32.0f;
    float turnSpeed    = 10.0f;
    float pushStrength = 50.0f;
    float pushRadius   = 0.75f;
    bool  enabled      = true;
};

struct InputSnapshot {
    InputState  keyboardMouse {};
    StickSample leftStick {}, rightStick {};
    bool        keyboardAssigned = true;
    bool        gamepadAssigned  = false;
    bool        gamepadJump      = false;
    bool        gamepadSprint    = false;
};

// Pure input translation and component-level movement arithmetic. These do not
// reach through IEntities; the scheduled system supplies the typed components.
auto TranslateSeatIntent(const InputSnapshot&) noexcept -> SeatIntent;
auto ReadInput(const IActionReader&, PlayerSeat seat = kPrimarySeat) -> SeatIntent;
void Apply(MovementComponent&, const ControllerComponent&, Components::CharacterMotorComponent&,
           const Components::CharacterMotorStateComponent*, const SeatIntent&, float cameraYawDegrees,
           float dt, bool freeze = false);

// Attach requires an existing live entity. No physics body is created,
// overwritten or retired here. These calls explicitly own the host/motor data.
bool Attach(IEntities&, Entity, const MovementComponent& = {}, const ControllerComponent& = {});
void Detach(IEntities&, Entity);

// Application composition helper: Start registers typed PrePhysics systems;
// Stop unregisters them before optionally detaching the host-owned components.
struct Layer {
    auto Start(IEngine&) -> COM::Result<void>;
    void Stop(IEngine&) noexcept;
    void Stop(IEngine*, bool detachControllers) noexcept;

  private:
    ScopedService _simulationService {};
    ScopedSystem  _movementSystem {};
    ScopedSystem  _pushPropsSystem {};
};

} // namespace ZHLN::Character
