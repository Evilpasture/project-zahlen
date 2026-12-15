// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "CharacterComponents.hpp"
#include <Zahlen/ECS/ScopedSystem.hpp>
#include <Zahlen/ECS/Systems.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/Input/ActionValues.hpp>
#include <Zahlen/Input/Input.hpp>
#include <string_view>

namespace ZHLN {
struct IEngine;
struct IEntities;
struct IActionReader;
struct ISimulation;
} // namespace ZHLN

namespace ZHLN::Character {

struct Input {
    static constexpr std::string_view kActionMap = "character";
    static constexpr ActionMapConfig  kDefaultMap {.name = kActionMap, .consumePhysicalInputs = false};

    Axis2DValue move ZHLN_ANNOTATION(Bind<InputBinding::WASD(), InputBinding::LeftStick2D()> {}) {};
    Axis2DValue look ZHLN_ANNOTATION(BindDelta<InputBinding::MouseDelta2D(0.15f, 0.15f)> {}) {};
    bool        lookActive ZHLN_ANNOTATION(Bind<InputBinding::Mouse(MouseButton::Right)> {}) = false;
    Axis2DValue lookStick ZHLN_ANNOTATION(BindDelta<InputBinding::RightStick2D(2.5f, -2.5f)> {}) {};
    float       zoom ZHLN_ANNOTATION(BindDelta<InputBinding::MouseWheel(0.5f), InputBinding::Composite1DGamepad(GamepadButton::DPadDown, GamepadButton::DPadUp, 0.25f)> {}) = 0.0f;
    bool        jump ZHLN_ANNOTATION(Bind<InputBinding::Key(KeyCode::Space), InputBinding::GamepadBtn(GamepadButton::South)> {})                                             = false;
    bool        sprint ZHLN_ANNOTATION(Bind<InputBinding::Key(KeyCode::LShift), InputBinding::GamepadBtn(GamepadButton::LeftThumb), InputBinding::GamepadAxis1D(GamepadAxis::LeftTrigger, 1.0f, 0.50f)> {}) = false;
};

// Host policy only. The engine owns fixed-step gravity, integration, character
// velocity commits, grounded readback, and render interpolation. Do not combine
// this driver and NativeCharacterController on the same entity/world.
//
// Gravity, acceleration, deceleration and jump speed are movement
// configuration and live on the engine's CharacterMotorComponent; this
// component carries what only the intent layer knows: facing turn rate,
// prop-push tuning, and the enable flag.
struct ControllerComponent {
    float turnSpeed    = 10.0f;
    float pushStrength = 50.0f;
    float pushRadius   = 0.75f;
    bool  enabled      = true;
};

// Pure input reading and component-level movement arithmetic. These do not
// reach through IEntities; the scheduled system supplies the typed components.
auto ReadInput(const IActionReader&, PlayerSeat seat = kPrimarySeat) -> SeatIntent;
void Apply(MovementComponent&, const ControllerComponent&, Components::CharacterMotorComponent&,
           const Components::CharacterMotorStateComponent*, const SeatIntent&, float cameraYawDegrees,
           float dt, bool freeze = false);

// Attach requires an existing live entity. No physics body is created,
// overwritten or retired here. These calls explicitly own the host/motor data.
// The motor argument is the motor configuration used only when the entity
// has no CharacterMotorComponent yet; an existing motor is preserved.
bool Attach(IEntities&, Entity, const MovementComponent& = {}, const ControllerComponent& = {},
            const Components::CharacterMotorComponent& motor = {});
void Detach(IEntities&, Entity);

// Application composition helper: Start registers the typed PrePhysics
// movement system and the FixedStep prop-push system;
// Stop unregisters them before optionally detaching the host-owned components.
struct Layer {
    auto Start(IEngine&) -> COM::Result<void>;
    void Stop(IEngine&) noexcept;
    void Stop(IEngine*, bool detachControllers) noexcept;

  private:
    ScopedSystem _movementSystem {};
    ScopedSystem _pushPropsSystem {};
};

} // namespace ZHLN::Character
