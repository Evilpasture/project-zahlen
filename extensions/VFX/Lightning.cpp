// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Lightning.hpp"

#include <Zahlen/Audio/Values.hpp>
#include <Zahlen/COM/IAudioDevice.hpp>
#include <Zahlen/COM/Types.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/Render/Components.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace ZHLN::VFX {
namespace {

constexpr size_t   kTrunkDepth    = 5;
constexpr size_t   kTrunkPoints   = (1u << kTrunkDepth) + 1u; // 33 vertices
constexpr size_t   kBranchPoints  = 7;
constexpr uint8_t  kMaxBranches   = 8;
constexpr uint32_t kFallbackSeed  = 0x9E3779B9u;

[[nodiscard]] bool IsFiniteVec(FVec3 v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

[[nodiscard]] uint32_t NextRandom(uint32_t& state) noexcept {
    uint32_t z = (state += 0x9E3779B9u);
    z          = (z ^ (z >> 16u)) * 0x85EBCA6Bu;
    z          = (z ^ (z >> 13u)) * 0xC2B2AE35u;
    return z ^ (z >> 16u);
}

[[nodiscard]] float NextSigned(uint32_t& state) noexcept {
    // Map upper 24 bits to [-1, 1].
    const float u = static_cast<float>(NextRandom(state) >> 8u) * (1.0f / 8388607.5f);
    return u - 1.0f;
}

[[nodiscard]] float NextUnit(uint32_t& state) noexcept {
    return static_cast<float>(NextRandom(state) >> 8u) * (1.0f / 16777216.0f);
}

void BuildOrthonormalBasis(FVec3 axis, FVec3& right, FVec3& forward) noexcept {
    const FVec3 helper = std::abs(axis.y) < 0.9f ? FVec3 {0.0f, 1.0f, 0.0f} : FVec3 {1.0f, 0.0f, 0.0f};
    right              = Cross(axis, helper).Normalized();
    forward            = Cross(axis, right).Normalized();
}

void EmitBolt(const LightningBoltComponent& bolt, IImmediateDraw& debugDraw) noexcept {
    const FVec3 delta  = bolt.target - bolt.start;
    const float lenSq  = delta.LengthSquared();
    if (!std::isfinite(lenSq) || lenSq <= 1e-6f || bolt.lifetime <= 0.0f) return;

    const float length = std::sqrt(lenSq);
    const FVec3 axis   = delta * (1.0f / length);
    FVec3       right {};
    FVec3       forward {};
    BuildOrthonormalBasis(axis, right, forward);

    uint32_t rng = bolt.seed != 0 ? bolt.seed : kFallbackSeed;

    std::array<FVec3, kTrunkPoints> trunk {};
    trunk[0]                = bolt.start;
    trunk[kTrunkPoints - 1] = bolt.target;

    float jitter = length * 0.14f;
    for (size_t step = kTrunkPoints - 1; step > 1; step >>= 1u) {
        const size_t half = step >> 1u;
        for (size_t i = 0; i < kTrunkPoints - 1; i += step) {
            const FVec3 mid = (trunk[i] + trunk[i + step]) * 0.5f;
            const FVec3 off = right * (NextSigned(rng) * jitter) + forward * (NextSigned(rng) * jitter);
            trunk[i + half] = mid + off;
        }
        jitter *= 0.55f;
    }

    const float progress = std::clamp(bolt.age / bolt.lifetime, 0.0f, 1.0f);
    const float fade     = 1.0f - progress;
    // Quick high-frequency flicker modulated onto the linear decay envelope.
    const float flicker  = 0.78f + 0.22f * std::sin(progress * 47.0f + static_cast<float>(bolt.seed & 0xFFu));
    const float alpha    = std::clamp(fade * flicker, 0.0f, 1.0f);
    if (alpha <= 0.001f) return;

    const float glow      = std::clamp(0.6f + bolt.intensity * 0.05f, 0.6f, 2.5f);
    const FVec4 coreStart {bolt.color.x * glow, bolt.color.y * glow, bolt.color.z * glow, alpha};
    const FVec4 coreEnd {1.0f, 1.0f, 1.0f, alpha * 0.9f};
    const float trunkWidth = std::clamp(length * 0.0075f, 0.05f, 0.35f) * (0.45f + 0.55f * fade);

    debugDraw.AddRibbon(COM::Span<const FVec3>(trunk.data(), trunk.size()), coreStart, coreEnd, trunkWidth);

    const uint8_t                   branches = std::min(bolt.branchCount, kMaxBranches);
    std::array<FVec3, kBranchPoints> branch {};
    const FVec4                     branchStart {bolt.color.x, bolt.color.y, bolt.color.z, alpha * 0.75f};
    const FVec4                     branchEnd {bolt.color.x, bolt.color.y, bolt.color.z, 0.0f};
    const float                     branchWidth = std::max(trunkWidth * 0.45f, 0.02f);

    for (uint8_t b = 0; b < branches; ++b) {
        const size_t anchorIdx = 3u + static_cast<size_t>(NextUnit(rng) * static_cast<float>(kTrunkPoints - 8u));
        const FVec3  anchor    = trunk[anchorIdx];
        const FVec3  lateral   = (right * NextSigned(rng) + forward * NextSigned(rng)).Normalized();
        const float  branchLen = length * (0.16f + 0.22f * NextUnit(rng));
        const FVec3  branchDir = (axis * 0.68f + lateral * 0.73f).Normalized();

        branch[0] = anchor;
        for (size_t k = 1; k < kBranchPoints; ++k) {
            const float t      = static_cast<float>(k) / static_cast<float>(kBranchPoints - 1u);
            const float spread = branchLen * 0.14f * t;
            branch[k]          = anchor + branchDir * (branchLen * t) +
                        right * (NextSigned(rng) * spread) + forward * (NextSigned(rng) * spread);
        }
        debugDraw.AddRibbon(COM::Span<const FVec3>(branch.data(), branch.size()), branchStart, branchEnd, branchWidth);
    }
}

} // namespace

auto SpawnLightningBolt(IEngine& engine, const LightningBoltComponent& bolt) -> COM::Result<Entity> {
    auto* entities = engine.Entities();
    if (entities == nullptr) return COM::Error::InvalidArgument;
    if (!IsFiniteVec(bolt.start) || !IsFiniteVec(bolt.target) || !IsFiniteVec(bolt.color) ||
        !std::isfinite(bolt.intensity) || bolt.intensity < 0.0f ||
        !std::isfinite(bolt.age) || bolt.age < 0.0f ||
        !std::isfinite(bolt.lifetime) || bolt.lifetime <= 0.0f ||
        (bolt.target - bolt.start).LengthSquared() <= 1e-6f) {
        return COM::Error::InvalidArgument;
    }

    LightningBoltComponent stored = bolt;
    if (stored.seed == 0) {
        stored.seed = kFallbackSeed;
    }

    const Components::TransformComponent boltTransform {.position = stored.target};
    const auto                           boltMatrix = boltTransform.GetLocalMatrix();
    const Entity                         boltEntity = entities->Spawn(
        stored,
        boltTransform,
        Components::WorldTransformComponent {.world = boltMatrix, .previous = boltMatrix}
    );
    if (boltEntity == Entity {}) {
        return COM::Error::AllocationFailed;
    }

    const float remaining = stored.lifetime - stored.age;
    if (remaining > 0.0f && stored.intensity > 0.0f) {
        const Components::TransformComponent lightLocal {.position = {0.0f, 0.5f, 0.0f}};
        const Components::TransformComponent lightWorld {.position = stored.target + FVec3 {0.0f, 0.5f, 0.0f}};
        const auto                           lightMatrix = lightWorld.GetLocalMatrix();
        const float                          lightRange  = std::clamp(stored.intensity * 1.5f, 8.0f, 80.0f);
        const Entity                         flash       = entities->Spawn(
            Components::HierarchyComponent {.parent = boltEntity},
            lightLocal,
            Components::WorldTransformComponent {.world = lightMatrix, .previous = lightMatrix},
            Components::LightComponent {
                .type      = LightType::Point,
                .color     = stored.color,
                .intensity = stored.intensity,
                .radius    = 0.5f,
                .range     = lightRange,
            },
            Components::LifespanComponent {
                .remaining = remaining,
                .total     = stored.lifetime,
                .fadeLight = true,
            }
        );
        if (flash == Entity {}) {
            entities->Despawn(boltEntity);
            return COM::Error::AllocationFailed;
        }
    }

    if (auto* audio = engine.Audio()) {
        audio->PostEvent(AudioEvent {
            .type     = AudioEventType::OneShot3D,
            .clip     = kLightningClip,
            .position = stored.target,
            .volume   = 0.9f,
        });
    }

    return boltEntity;
}

void StepLightning(IEntities& entities, IImmediateDraw& debugDraw, FrameDt dt) noexcept {
    const float step = (std::isfinite(dt.value) && dt.value > 0.0f) ? dt.value : 0.0f;
    for (Entity entity: entities.EntitiesWith<LightningBoltComponent>()) {
        if (entities.Get<Components::PendingDestroy>(entity) != nullptr) continue;
        auto* bolt = entities.Get<LightningBoltComponent>(entity);
        if (bolt == nullptr) continue;
        bolt->age += step;
        if (bolt->age >= bolt->lifetime || !std::isfinite(bolt->age) || bolt->lifetime <= 0.0f) {
            entities.Despawn(entity);
            continue;
        }
        EmitBolt(*bolt, debugDraw);
    }
}

void StepLightning(IEngine& engine, FrameDt dt) noexcept {
    auto* entities  = engine.Entities();
    auto* debugDraw = engine.ImmediateDraw();
    if (entities == nullptr || debugDraw == nullptr) return;
    StepLightning(*entities, *debugDraw, dt);
}

} // namespace ZHLN::VFX
