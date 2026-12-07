// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "CharacterComponents.hpp"
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/Input/Input.hpp>
namespace ZHLN {
struct IEngine;
struct IEntities;
struct IActionContext;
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
// Pure arithmetic shared with the retained native input adapter.
auto TranslateSeatIntent(const InputSnapshot&) noexcept -> SeatIntent;
auto ReadInput(const IActionContext&, PlayerSeat seat = kPrimarySeat) -> SeatIntent;
// Attach requires an existing live entity. No physics body is created,
// overwritten or retired here. These calls explicitly own the host/motor data.
bool Attach(IEntities&, Entity, const MovementComponent& = {}, const ControllerComponent& = {});
void Detach(IEntities&, Entity);
// Feed an explicit snapshot (AI, replay, deterministic tests), or call Step to
// read each entity's routed seat and the previous resolved main-camera yaw.
void Apply(IEntities&, Entity, const SeatIntent&, float cameraYawDegrees, float dt, bool freeze = false);
void PushProps(IEntities&, ISimulation&, float dt);
void Step(IEngine&, float dt);
struct Layer {
    void Tick(IEngine& engine, float dt) {
        Step(engine, dt);
    }
    void Stop(IEngine& engine);
};
} // namespace ZHLN::Character
