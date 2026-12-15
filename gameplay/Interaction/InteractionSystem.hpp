// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "InteractionComponents.hpp"

#include <Zahlen/Common.h>
#include <Zahlen/ECS/ScopedSystem.hpp>
#include <Zahlen/ECS/Systems.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/Input/ActionValues.hpp>

#include <string_view>
#include <type_traits>

namespace ZHLN {
struct IAudioDevice;
struct IEngine;
struct IEntities;
struct ISimulation;
} // namespace ZHLN

namespace ZHLN::Interaction {

struct Input {
    static constexpr std::string_view kActionMap = "interaction";
    static constexpr ActionMapConfig  kDefaultMap {.name = kActionMap, .consumePhysicalInputs = false};

    bool use ZHLN_ANNOTATION(Bind<InputBinding::Key(KeyCode::E)> {}) = false;
};

struct UseIntent {
    bool use        = false;
    bool wasUseDown = false;

    [[nodiscard]] constexpr auto JustPressed() const noexcept -> bool {
        return use && !wasUseDown;
    }
};

// Fixed-layout output request emitted by the scheduled movement systems. The
// host layer drains these events outside the parallel Update graph and performs
// the dynamic Source-style dispatch (FireEntityOutputs / FireEntityInput).
// When `input` is non-empty, the dispatcher also fires that input on `target`.
struct EntityOutputEvent {
    Entity   entity {};
    String64 event {};
    String64 target {};
    String64 input {};
};
static_assert(std::is_standard_layout_v<EntityOutputEvent>);
static_assert(std::is_trivially_copyable_v<EntityOutputEvent>);

// --- Signature-driven movement ----------------------------------------------
//
// The two scheduled movement systems declare exactly what they touch: a
// writable door / button component, a writable transform, and an optional
// read-only kinematic body. They mutate only those components and publish
// EntityOutputEvent through the declared event writer. They do not receive
// IEntities, ISimulation, IAudioDevice, or AudioPost: dynamic entity I/O and
// kinematic pose synchronization run single-threaded in Layer::Tick.
//
// See todo/com_only_refactor.md (phase 3.2): trigger/teleport I/O remains
// deferred to the host layer.
using DoorMovementQuery = Query<
    DoorComponent&, Components::TransformComponent&, const Components::KinematicBodyComponent*>;
using ButtonMovementQuery = Query<
    ButtonComponent&, Components::TransformComponent&, const Components::KinematicBodyComponent*>;

ZHLN_STATIC_API void AdvanceDoors(
    DoorMovementQuery doors, FrameDt dt, EventWriter<EntityOutputEvent> outputs);
ZHLN_STATIC_API void AdvanceButtons(
    ButtonMovementQuery buttons, FrameDt dt, EventWriter<EntityOutputEvent> outputs);

// Deferred Source-style proximity / entity-I/O interaction over IEntities.
// This is intentionally host-driven, not a scheduled system.
class ZHLN_STATIC_API InteractionSystem {
  public:
    using UseIntent = Interaction::UseIntent;

    static void Update(IEntities& entities, UseIntent useIntent = {}, ISimulation* physics = nullptr,
                       IAudioDevice* audio = nullptr);
};

// The IEntities overloads are replay adapters for tests and hosts that are not
// running a scheduler. They share the plain internal movement implementation
// with the scheduled systems, then dispatch outputs immediately.
class ZHLN_STATIC_API DoorMovementSystem {
  public:
    static void Update(IEntities& entities, float dt, ISimulation* physics = nullptr,
                       IAudioDevice* audio = nullptr);
};

class ZHLN_STATIC_API ButtonMovementSystem {
  public:
    static void Update(IEntities& entities, float dt, ISimulation* physics = nullptr,
                       IAudioDevice* audio = nullptr);
};

// Host-side remainder: drain committed output events, run dynamic I/O, then
// synchronize kinematic body poses from the transforms the scheduled systems
// last wrote. Door/button movement itself no longer runs here.
ZHLN_STATIC_API void Step(IEngine& engine, float dt, bool& wasUseDown);

struct Layer {
    auto Start(IEngine& engine) -> COM::Result<void>;
    void Tick(IEngine& engine, float dt) { Step(engine, dt, _wasUseDown); }
    void Stop(IEngine&) noexcept { Reset(); }
    // For COM plugins whose OnStop may be called with a null engine pointer:
    // the guards must still be reset while the callback code is mapped.
    void Reset() noexcept;

  private:
    bool         _wasUseDown   = false;
    ScopedSystem _doorSystem   {};
    ScopedSystem _buttonSystem {};
};

} // namespace ZHLN::Interaction
