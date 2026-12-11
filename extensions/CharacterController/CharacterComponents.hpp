// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Zahlen/Math/Quat.hpp>

namespace ZHLN::Character {

struct SeatIntent {
    float moveX     = 0.0f;
    float moveZ     = 0.0f;
    float lookYaw   = 0.0f;
    float lookPitch = 0.0f;
    float zoom      = 0.0f;
    bool  jump      = false;
    bool  sprint    = false;
};

// Character movement policy and presentation state. The engine's
// CharacterMotorStateComponent remains authoritative for physics velocity and
// grounded status; this component stores requested movement, tuning, timers,
// and orientation interpolation state. The constants (speed 7, sprint 1.65x,
// jump force 12) are controller tuning, not physics state.
struct MovementComponent {
    Quat orientation     = Quat::Identity();
    Quat prevOrientation = Quat::Identity();

    float inputX           = 0.0f;
    float inputZ           = 0.0f;
    float speed            = 7.0f;
    float sprintMultiplier = 1.65f;
    float jumpForce        = 12.0f;
    float landingTimer     = 0.0f;
    float jumpDelayTimer   = 0.0f;
    float acceleration     = 25.0f;
    float deceleration     = 30.0f;

    bool jumpRequested = false;
    // Previous-frame edge history for landing effects; current grounded state
    // and velocity are authoritative in CharacterMotorStateComponent.
    bool wasGrounded   = true;
    bool isSprinting   = false;
};

// Per-entity raw-intent buffer: the input phase writes device state into it,
// the player-intent phase consumes it relative to the camera. Look deltas
// and zoom are kept for scripted cameras that read them through Lua.
struct InputComponent {
    float localMoveX     = 0.0f;
    float localMoveZ     = 0.0f;
    float lookYawDelta   = 0.0f;
    float lookPitchDelta = 0.0f;
    float zoomDelta      = 0.0f;
    bool  wantsToJump    = false;
    bool  wantsToSprint  = false;
};

} // namespace ZHLN::Character
