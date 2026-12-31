// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Zahlen/Audio/Types.hpp>
#include <Zahlen/COM/IImmediateDraw.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/Core/COM/Types.hpp>
#include <Zahlen/ECS/Entity.hpp>
#include <Zahlen/Engine/FrameTypes.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <cstdint>
#include <type_traits>

namespace ZHLN::VFX {

inline constexpr AudioClipID kLightningClip = HashAudioClipID("vfx/lightning_strike");

// Authored parameters and elapsed age for one active lightning bolt entity.
// Owns no GPU buffers; StepLightning generates deterministic polylines each
// frame and submits them via IImmediateDraw::AddRibbon.
struct LightningBoltComponent {
    FVec3    start {};
    FVec3    target {};
    FVec3    color {0.88f, 0.95f, 1.0f};
    float    intensity   = 20.0f;
    float    age         = 0.0f;
    float    lifetime    = 0.25f;
    uint32_t seed        = 0;
    uint8_t  branchCount = 3;
};

static_assert(std::is_standard_layout_v<LightningBoltComponent> && std::is_trivially_copyable_v<LightningBoltComponent>);

// Spawns a bolt entity with LightningBoltComponent, an ephemeral child point
// light with LifespanComponent (fadeLight = true), and posts one 3D thunder
// audio event (kLightningClip) when an audio device is present.
[[nodiscard]] auto SpawnLightningBolt(IEngine& engine, const LightningBoltComponent& bolt) -> COM::Result<Entity>;

// Advances every live LightningBoltComponent by dt, despawns bolts whose age
// reaches lifetime, and submits camera-facing trunk and forked branch ribbons
// for surviving bolts to debugDraw with zero heap allocations. Call from the
// main thread before FinishFrame (for example OnBeforeRender).
void StepLightning(IEntities& entities, IImmediateDraw& debugDraw, FrameDt dt) noexcept;

// Convenience overload forwarding engine.Entities() and engine.ImmediateDraw().
void StepLightning(IEngine& engine, FrameDt dt) noexcept;

} // namespace ZHLN::VFX
