// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#include "CharacterController.hpp"

#include <FreeCam/FreeCam.hpp>
#include <Zahlen/COM/IActionReader.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/ISimulation.hpp>
#include <Zahlen/Math/Angles.hpp>
#include <Zahlen/Math/Transform.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <utility>

namespace ZHLN::Character {
namespace {

auto Finite(float value) noexcept -> float {
    return std::isfinite(value) ? value : 0.0f;
}

auto NonNegative(float value) noexcept -> float {
    return std::max(Finite(value), 0.0f);
}

bool Usable(IEntities& entities, Entity entity) {
    return entities.IsAlive(entity) && !entities.Get<Components::PendingDestroy>(entity);
}

using CharacterQuery = Query<
    MovementComponent&, const ControllerComponent&, Components::CharacterMotorComponent&,
    InputComponent*, const Components::CharacterMotorStateComponent*,
    const Components::PlayerSeatComponent*, Without<Components::PendingDestroy>
>;
using MainCameraQuery = Query<
    const Components::CameraComponent&, const Components::MainCameraTagComponent&, const FreeCam::TagComponent*
>;
using PropQuery = Query<
    const ControllerComponent&, const Components::CharacterBodyComponent&, Without<Components::PendingDestroy>
>;

void DriveCharacters(CharacterQuery characters, MainCameraQuery mainCamera, ActionReader actions, FrameDt dt) {
    if (!std::isfinite(dt.value) || dt.value <= 0.0f || mainCamera.Count() != 1) {
        return;
    }

    float yawDegrees = 0.0f;
    bool freeze = false;
    mainCamera.Each([&](
        const Components::CameraComponent& camera, const Components::MainCameraTagComponent&,
        const FreeCam::TagComponent* freeCamera
    ) {
        yawDegrees = camera.camera.yaw.value;
        freeze = freeCamera != nullptr;
    });

    characters.EachWithEntity([&](
        Entity, MovementComponent& movement, const ControllerComponent& policy,
        Components::CharacterMotorComponent& motor, InputComponent* input,
        const Components::CharacterMotorStateComponent* state,
        const Components::PlayerSeatComponent* playerSeat
    ) {
        const PlayerSeat seat = playerSeat != nullptr ? playerSeat->seat : kPrimarySeat;
        const SeatIntent intent = actions ? ReadInput(*actions.Get(), seat) : SeatIntent {};
        Apply(movement, policy, motor, state, intent, yawDegrees, dt.value, freeze);

        if (input != nullptr) {
            *input = InputComponent {
                .localMoveX = intent.moveX,
                .localMoveZ = intent.moveZ,
                .lookYawDelta = intent.lookYaw,
                .lookPitchDelta = intent.lookPitch,
                .zoomDelta = intent.zoom,
                .wantsToJump = intent.jump,
                .wantsToSprint = intent.sprint,
            };
        }
    });
}

void PushPropsSystem(PropQuery props, Res<ISimulation> simulation, FrameDt dt) {
    if (!std::isfinite(dt.value) || dt.value <= 0.0f || !simulation) {
        return;
    }

    ISimulation& physics = *simulation;
    // The former native controller applied an impulse per fixed tick. Scale by
    // elapsed host time so policy remains stable at 30/60/144 Hz.
    const float stepScale = dt.value * 60.0f;
    props.EachWithEntity([&](Entity, const ControllerComponent& policy, const Components::CharacterBodyComponent& body) {
        if (!policy.enabled || body.bodyID == Physics::CharacterID {}) {
            return;
        }
        const auto position = physics.BodyPosition(body.bodyID);
        if (!position.HasValue()) {
            return;
        }
        const auto velocity = physics.CharacterVelocity(body.bodyID);
        if (velocity.LengthSquared() < 0.01f) {
            return;
        }

        for (const auto other: physics.BodiesInSphere(position.Value(), NonNegative(policy.pushRadius))) {
            if (other == body.bodyID || !physics.IsBodyDynamic(other)) {
                continue;
            }
            const auto otherPosition = physics.BodyPosition(other);
            if (!otherPosition.HasValue()) {
                continue;
            }
            const auto delta = (position.Value() - otherPosition.Value()).Cast<float>();
            const auto length = delta.Length();
            if (length < 0.0001f) {
                continue;
            }
            const auto normal = delta / length;
            const auto approach = Dot(velocity, normal);
            if (approach >= -0.01f) {
                continue;
            }
            auto impulse = -normal * (-approach * NonNegative(policy.pushStrength) * stepScale);
            impulse.y = std::max(impulse.y, 0.0f);
            if (const auto dynamic = physics.AsDynamic(other)) {
                physics.AddImpulse(dynamic, impulse);
            }
        }
    });
}

} // namespace

auto TranslateSeatIntent(const InputSnapshot& snapshot) noexcept -> SeatIntent {
    SeatIntent intent;
    const auto& keyboard = snapshot.keyboardMouse;
    if (snapshot.keyboardAssigned) {
        intent.moveX = float(keyboard.IsKeyDown(KeyCode::D)) - float(keyboard.IsKeyDown(KeyCode::A));
        intent.moveZ = float(keyboard.IsKeyDown(KeyCode::W)) - float(keyboard.IsKeyDown(KeyCode::S));
        if (keyboard.IsMouseButtonDown(MouseButton::Right)) {
            intent.lookYaw = Finite(keyboard.mouseDeltaX) * 0.15f;
            intent.lookPitch = Finite(keyboard.mouseDeltaY) * 0.15f;
        }
        if (std::abs(keyboard.mouseWheel) > 0.01f) {
            intent.zoom = Finite(keyboard.mouseWheel) * 0.5f;
        }
        intent.jump = keyboard.IsKeyDown(KeyCode::Space);
        intent.sprint = keyboard.IsKeyDown(KeyCode::LShift);
    }
    if (snapshot.gamepadAssigned) {
        intent.moveX += Finite(snapshot.leftStick.x);
        intent.moveZ += Finite(snapshot.leftStick.y);
        intent.lookYaw += Finite(snapshot.rightStick.x) * 2.5f;
        intent.lookPitch -= Finite(snapshot.rightStick.y) * 2.5f;
        intent.jump |= snapshot.gamepadJump;
        intent.sprint |= snapshot.gamepadSprint;
    }
    const auto length = std::hypot(intent.moveX, intent.moveZ);
    if (length > 1.0f) {
        intent.moveX /= length;
        intent.moveZ /= length;
    }
    return intent;
}

auto ReadInput(const IActionReader& input, PlayerSeat seat) -> SeatIntent {
    if (!seat.IsValid()) {
        return {};
    }
    const InputRoutingConfig routing = input.GetRouting();
    InputSnapshot snapshot;
    snapshot.keyboardAssigned = routing.keyboardMouseSeatMask.Contains(seat);
    if (snapshot.keyboardAssigned) {
        for (const auto key: {KeyCode::W, KeyCode::S, KeyCode::A, KeyCode::D, KeyCode::Space, KeyCode::LShift}) {
            snapshot.keyboardMouse.SetKey(key, input.KeyDown(key, seat));
        }
        snapshot.keyboardMouse.SetMouseButton(MouseButton::Right, input.MouseButtonDown(MouseButton::Right, seat));
        const auto mouse = input.MouseDelta(seat);
        snapshot.keyboardMouse.mouseDeltaX = mouse.x;
        snapshot.keyboardMouse.mouseDeltaY = mouse.y;
        snapshot.keyboardMouse.mouseWheel = input.MouseWheel(seat);
    }

    float padZoom = 0.0f;
    for (size_t i = 0; i < kMaxGamepads; ++i) {
        const GamepadSlot slot {static_cast<uint8_t>(i)};
        if (!input.GamepadConnected(slot) || input.GamepadSeat(slot) != seat) {
            continue;
        }
        snapshot.gamepadAssigned = true;
        snapshot.leftStick = input.GamepadLeftStick(slot);
        snapshot.rightStick = input.GamepadRightStick(slot);
        snapshot.gamepadJump = input.GamepadButtonDown(slot, GamepadButton::South);
        snapshot.gamepadSprint = input.GamepadButtonDown(slot, GamepadButton::LeftThumb) ||
                                 input.GamepadLeftTrigger(slot) >= 0.5f;
        padZoom = (float(input.GamepadButtonDown(slot, GamepadButton::DPadUp)) -
                   float(input.GamepadButtonDown(slot, GamepadButton::DPadDown))) * 0.25f;
        break;
    }
    auto intent = TranslateSeatIntent(snapshot);
    intent.zoom += padZoom;
    return intent;
}

bool Attach(IEntities& entities, Entity entity, const MovementComponent& movement, const ControllerComponent& policy) {
    if (!Usable(entities, entity)) {
        return false;
    }
    // Fail closed on a native typed Movement family rather than creating a
    // parallel dynamic family that its native systems would never read.
    if (!entities.Attach(entity, movement)) {
        return false;
    }
    if (!entities.Attach(entity, InputComponent {}) || !entities.Attach(entity, Components::CharacterMotorComponent {}) ||
        !entities.Attach(entity, policy)) {
        Detach(entities, entity);
        return false;
    }
    return true;
}

void Detach(IEntities& entities, Entity entity) {
    entities.Detach<ControllerComponent>(entity);
    entities.Detach<InputComponent>(entity);
    entities.Detach<MovementComponent>(entity);
    entities.Detach<Components::CharacterMotorComponent>(entity);
    entities.Detach<Components::CharacterMotorStateComponent>(entity);
}

void Apply(
    MovementComponent& move, const ControllerComponent& policy, Components::CharacterMotorComponent& motor,
    const Components::CharacterMotorStateComponent* state, const SeatIntent& intent,
    float yawDegrees, float dt, bool freeze
) {
    if (!std::isfinite(dt) || dt <= 0.0f) {
        return;
    }

    const bool grounded = state != nullptr && state->grounded;
    if (grounded && !move.wasGrounded) {
        move.landingTimer = 0.25f;
    }
    move.wasGrounded = grounded;
    move.landingTimer = std::max(move.landingTimer - dt, 0.0f);
    move.jumpDelayTimer = std::max(move.jumpDelayTimer - dt, 0.0f);

    const bool active = policy.enabled && !freeze;
    const float yaw = DegF {Finite(yawDegrees)}.ToRadians().value;
    float x = active ? std::clamp(Finite(intent.moveZ), -1.0f, 1.0f) * std::cos(yaw) -
                           std::clamp(Finite(intent.moveX), -1.0f, 1.0f) * std::sin(yaw)
                     : 0.0f;
    float z = active ? std::clamp(Finite(intent.moveZ), -1.0f, 1.0f) * std::sin(yaw) +
                           std::clamp(Finite(intent.moveX), -1.0f, 1.0f) * std::cos(yaw)
                     : 0.0f;
    const auto length = std::hypot(x, z);
    // Preserve the native controller's camera-relative, normalized gait rule.
    if (length > 0.001f) {
        x /= length;
        z /= length;
    } else {
        x = 0.0f;
        z = 0.0f;
    }

    move.inputX = x;
    move.inputZ = z;
    move.isSprinting = active && intent.sprint && length > 0.001f;
    move.jumpRequested = active && intent.jump && grounded;
    const float speed = NonNegative(move.speed) * (move.jumpDelayTimer > 0.0f ? 0.25f : 1.0f) *
                        (move.isSprinting ? std::max(Finite(move.sprintMultiplier), 1.0f) : 1.0f);
    motor.desiredVelocity = {x * speed, 0.0f, z * speed};
    motor.acceleration = NonNegative(move.acceleration);
    motor.deceleration = NonNegative(move.deceleration);
    motor.gravity = NonNegative(policy.gravity);
    motor.jumpSpeed = NonNegative(move.jumpForce);
    // A no-substep frame must not erase a previously queued jump request.
    motor.jumpRequested |= move.jumpRequested;
    if (!active) {
        motor.jumpRequested = false;
    }

    move.prevOrientation = move.orientation;
    const float velocityX = state != nullptr ? state->velocity.x : 0.0f;
    const float velocityZ = state != nullptr ? state->velocity.z : 0.0f;
    if (velocityX * velocityX + velocityZ * velocityZ > 0.1f) {
        const auto halfAngle = (std::atan2(-velocityZ, velocityX) + std::numbers::pi_v<float> * 0.5f) * 0.5f;
        move.orientation = Slerp(
            move.orientation, Quat {0, std::sin(halfAngle), 0, std::cos(halfAngle)},
            std::clamp(NonNegative(policy.turnSpeed) * dt, 0.0f, 1.0f));
    }
    motor.desiredFacing = move.orientation;
    motor.driveFacing = true;
}

auto Layer::Start(IEngine& engine) -> COM::Result<void> {
    _movementSystem.Reset();
    _pushPropsSystem.Reset();
    _simulationService.Reset();

    auto* services = engine.Services();
    auto* scheduler = engine.Scheduler();
    auto* simulation = engine.Simulation();
    if (services == nullptr || scheduler == nullptr || simulation == nullptr) {
        return COM::Error::SubsystemFailure;
    }

    const auto service = _simulationService.Register<ISimulation>(
        *services, simulation, ServiceRegisterFlags::ReplaceExisting);
    if (!service.HasValue()) {
        return COM::Error::SubsystemFailure;
    }

    // DriveCharacters touches only ECS/input. Keep ISimulation access isolated
    // to the single prop-push callback, rather than racing service access across
    // two systems in the same stage.
    auto movement = AddSystem<&DriveCharacters>(*scheduler, System::Stage::PrePhysics);
    if (!movement.has_value()) {
        _simulationService.Reset();
        return COM::Error::SubsystemFailure;
    }
    _movementSystem = std::move(movement.value());

    auto pushProps = AddSystem<&PushPropsSystem>(*scheduler, System::Stage::PrePhysics);
    if (!pushProps.has_value()) {
        _movementSystem.Reset();
        _simulationService.Reset();
        return COM::Error::SubsystemFailure;
    }
    _pushPropsSystem = std::move(pushProps.value());
    return COM::Success;
}

void Layer::Stop(IEngine& engine) noexcept {
    Stop(&engine, true);
}

void Layer::Stop(IEngine* engine, bool detachControllers) noexcept {
    _movementSystem.Reset();
    _pushPropsSystem.Reset();
    _simulationService.Reset();

    if (!detachControllers || engine == nullptr) {
        return;
    }
    auto* entities = engine->Entities();
    if (entities == nullptr) {
        return;
    }
    for (const auto entity: entities->EntitiesWith<ControllerComponent>()) {
        Detach(*entities, entity);
    }
}

} // namespace ZHLN::Character
