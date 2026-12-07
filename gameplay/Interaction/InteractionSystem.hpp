// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "InteractionComponents.hpp"
#include <Zahlen/Common.h>

namespace ZHLN {
struct IActionContext;
struct IAudioDevice;
struct IEngine;
struct IEntities;
struct ISimulation;
} // namespace ZHLN

namespace ZHLN::Interaction {

struct UseIntent {
    bool use        = false;
    bool wasUseDown = false;

    [[nodiscard]] constexpr auto JustPressed() const noexcept -> bool {
        return use && !wasUseDown;
    }
};

// Host-side E-key proximity and trigger volume interaction over COM::IEntities.
class ZHLN_STATIC_API InteractionSystem {
  public:
    using UseIntent = Interaction::UseIntent;

    static void Update(IEntities& entities, UseIntent useIntent = {}, ISimulation* physics = nullptr,
                       IAudioDevice* audio = nullptr);
};

// Linear (sliding) and angular (rotating) door movement over COM::IEntities.
class ZHLN_STATIC_API DoorMovementSystem {
  public:
    static void Update(IEntities& entities, float dt, ISimulation* physics = nullptr,
                       IAudioDevice* audio = nullptr);
};

// Button depression, wait timer, return animation and output firing over COM::IEntities.
class ZHLN_STATIC_API ButtonMovementSystem {
  public:
    static void Update(IEntities& entities, float dt, ISimulation* physics = nullptr,
                       IAudioDevice* audio = nullptr);
};

ZHLN_STATIC_API void Step(IEngine& engine, float dt, bool& wasUseDown);

struct Layer {
    bool wasUseDown = false;

    void Tick(IEngine& engine, float dt) {
        Step(engine, dt, wasUseDown);
    }
    void Stop(IEngine&) noexcept {
        wasUseDown = false;
    }
};

} // namespace ZHLN::Interaction
