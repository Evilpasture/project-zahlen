// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Explosion.hpp"

#include <Zahlen/Audio/AudioValues.hpp>
#include <Zahlen/COM/IAudioDevice.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/IServiceRegistry.hpp>
#include <Zahlen/COM/ISimulation.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/Math/Quat.hpp>
#include <Zahlen/Physics/PhysicsValues.hpp>
#include <Zahlen/Render/ParticleEmitter.hpp>
#include <Zahlen/Render/PrimitiveResources.hpp>
#include <Zahlen/Render/RenderComponents.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace ZHLN::VFX {
namespace {

constexpr uint32_t kTexSize = 32;

[[nodiscard]] bool IsFiniteVec(FVec3 v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

[[nodiscard]] uint32_t NextRandom(uint32_t& state) noexcept {
    uint32_t z = (state += 0x9E3779B9u);
    z          = (z ^ (z >> 16u)) * 0x85EBCA6Bu;
    z          = (z ^ (z >> 13u)) * 0xC2B2AE35u;
    return z ^ (z >> 16u);
}

[[nodiscard]] float NextUnit(uint32_t& state) noexcept {
    return static_cast<float>(NextRandom(state) >> 8u) * (1.0f / 16777216.0f);
}

[[nodiscard]] uint8_t ToByte(float v) noexcept {
    return static_cast<uint8_t>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f);
}

[[nodiscard]] std::vector<uint8_t> BuildSmokePixels() {
    std::vector<uint8_t> pixels(static_cast<size_t>(kTexSize) * kTexSize * 4u);
    for (uint32_t y = 0; y < kTexSize; ++y) {
        const float ny = (static_cast<float>(y) + 0.5f) / static_cast<float>(kTexSize) * 2.0f - 1.0f;
        for (uint32_t x = 0; x < kTexSize; ++x) {
            const float  nx    = (static_cast<float>(x) + 0.5f) / static_cast<float>(kTexSize) * 2.0f - 1.0f;
            const float  r     = std::sqrt(nx * nx + ny * ny);
            const float  t     = std::clamp(1.0f - r, 0.0f, 1.0f);
            const float  alpha = t * t * (3.0f - 2.0f * t);
            const size_t idx   = (static_cast<size_t>(y) * kTexSize + x) * 4u;
            pixels[idx + 0]    = 255;
            pixels[idx + 1]    = 255;
            pixels[idx + 2]    = 255;
            pixels[idx + 3]    = ToByte(alpha);
        }
    }
    return pixels;
}

[[nodiscard]] std::vector<uint8_t> BuildCraterPixels() {
    std::vector<uint8_t> pixels(static_cast<size_t>(kTexSize) * kTexSize * 4u);
    for (uint32_t y = 0; y < kTexSize; ++y) {
        const float ny = (static_cast<float>(y) + 0.5f) / static_cast<float>(kTexSize) * 2.0f - 1.0f;
        for (uint32_t x = 0; x < kTexSize; ++x) {
            const float  nx    = (static_cast<float>(x) + 0.5f) / static_cast<float>(kTexSize) * 2.0f - 1.0f;
            const float  r     = std::sqrt(nx * nx + ny * ny);
            const float  edge  = std::clamp(1.0f - r, 0.0f, 1.0f);
            const float  rim   = std::exp(-((r - 0.62f) * (r - 0.62f)) * 26.0f) * 0.14f;
            const float  shade = std::clamp(0.06f + r * 0.12f + rim, 0.0f, 1.0f);
            const float  alpha = edge * edge * (3.0f - 2.0f * edge);
            const size_t idx   = (static_cast<size_t>(y) * kTexSize + x) * 4u;
            const uint8_t b    = ToByte(shade);
            pixels[idx + 0]    = b;
            pixels[idx + 1]    = ToByte(shade * 0.92f);
            pixels[idx + 2]    = ToByte(shade * 0.85f);
            pixels[idx + 3]    = ToByte(alpha);
        }
    }
    return pixels;
}

void Rollback(IEntities& entities, SpawnedExplosion& spawned) noexcept {
    if (spawned.flashLight != Entity {}) entities.Despawn(spawned.flashLight);
    if (spawned.smokeEmitter != Entity {}) entities.Despawn(spawned.smokeEmitter);
    if (spawned.debrisEmitter != Entity {}) entities.Despawn(spawned.debrisEmitter);
    if (spawned.crater != Entity {}) entities.Despawn(spawned.crater);
    for (uint32_t i = 0; i < spawned.physicalDebrisCount; ++i) {
        if (spawned.physicalDebris[i] != Entity {}) entities.Despawn(spawned.physicalDebris[i]);
    }
    spawned = {};
}

} // namespace

auto AcquireExplosionTextures(ITextureCache& textures) -> COM::Result<ExplosionTextures> {
    const Extent2D extent {.width = kTexSize, .height = kTexSize};
    const auto     smokePixels = BuildSmokePixels();
    const auto     smoke       = textures.AcquireTexture(
        COM::StringView(kSmokeTextureName), extent, smokePixels, TextureFormat::RGBA8_SRGB, MipMode::Single
    );
    if (!smoke.HasValue()) return smoke.Error();

    const auto craterPixels = BuildCraterPixels();
    const auto crater       = textures.AcquireTexture(
        COM::StringView(kCraterTextureName), extent, craterPixels, TextureFormat::RGBA8_SRGB, MipMode::Single
    );
    if (!crater.HasValue()) {
        textures.ReleaseTexture(smoke.Value());
        return crater.Error();
    }
    return ExplosionTextures {.smoke = smoke.Value(), .crater = crater.Value()};
}

void ReleaseExplosionTextures(ITextureCache& textures, ExplosionTextures ids) noexcept {
    if (ids.smoke.IsValid()) textures.ReleaseTexture(ids.smoke);
    if (ids.crater.IsValid()) textures.ReleaseTexture(ids.crater);
}

auto SpawnExplosion(
    IEngine& engine,
    ISceneResourceCache& cache,
    const ExplosionConfig& config
) -> COM::Result<SpawnedExplosion> {
    auto* entities = engine.Entities();
    if (entities == nullptr) return COM::Error::InvalidArgument;
    if (!IsFiniteVec(config.origin) || !IsFiniteVec(config.normal) ||
        !std::isfinite(config.scale) || config.scale <= 0.0f ||
        !std::isfinite(config.flashDuration) || config.flashDuration < 0.0f ||
        !std::isfinite(config.smokeDuration) || config.smokeDuration < 0.0f ||
        !std::isfinite(config.debrisDuration) || config.debrisDuration < 0.0f ||
        !std::isfinite(config.craterDuration) || config.craterDuration < 0.0f) {
        return COM::Error::InvalidArgument;
    }
    if (config.physicalDebrisCount > 0 && engine.Simulation() == nullptr) {
        return COM::Error::InvalidArgument;
    }

    const FVec3 normal = config.normal.LengthSquared() > 1e-6f ? config.normal.Normalized() : FVec3 {0.0f, 1.0f, 0.0f};
    const bool  heavy  = config.kind == ExplosionKind::Artillery;
    const float s      = config.scale * (heavy ? 1.5f : 1.0f);

    TextureID smokeTex  = config.textures.smoke;
    TextureID craterTex = config.textures.crater;
    if ((!smokeTex.IsValid() || !craterTex.IsValid()) && engine.Services() != nullptr) {
        if (auto texCache = engine.Services()->Query<ITextureCache>()) {
            if (!smokeTex.IsValid()) {
                if (const auto found = texCache->Find(COM::StringView(kSmokeTextureName)); found.HasValue()) {
                    smokeTex = found.Value();
                }
            }
            if (!craterTex.IsValid()) {
                if (const auto found = texCache->Find(COM::StringView(kCraterTextureName)); found.HasValue()) {
                    craterTex = found.Value();
                }
            }
        }
    }

    SpawnedExplosion out {};

    // 1. Ephemeral flash point light with linear fade via TickLifespans.
    if (config.flashDuration > 0.0f) {
        const Components::TransformComponent tf {.position = config.origin + normal * (0.5f * s)};
        const auto                           mat = tf.GetLocalMatrix();
        out.flashLight                           = entities->Spawn(
            tf,
            Components::WorldTransformComponent {.world = mat, .previous = mat},
            Components::LightComponent {
                .type      = LightType::Point,
                .color     = {1.0f, 0.74f, 0.36f},
                .intensity = 45.0f * s,
                .radius    = 0.4f * s,
                .range     = 18.0f * s,
            },
            Components::LifespanComponent {
                .remaining = config.flashDuration,
                .total     = config.flashDuration,
                .fadeLight = true,
            }
        );
        if (out.flashLight == Entity {}) {
            Rollback(*entities, out);
            return COM::Error::AllocationFailed;
        }
    }

    // 2. Fireball / rising smoke billboard particle emitter.
    if (config.smokeDuration > 0.0f) {
        Particles::Emitter emitter {};
        emitter.gravity        = {0.0f, 2.2f * s, 0.0f};
        emitter.drag           = 1.4f;
        emitter.turbulence     = {1.2f, 0.8f, 1.2f};
        emitter.turbulenceFreq = 0.6f;
        emitter.spawnRadius    = 0.35f * s;
        emitter.initVelMin     = {-3.5f * s, 1.5f * s, -3.5f * s};
        emitter.initVelMax     = {3.5f * s, 6.5f * s, 3.5f * s};
        emitter.lifetimeMin    = std::min(config.smokeDuration * 0.45f, 0.6f);
        emitter.lifetimeMax    = config.smokeDuration;
        emitter.startColor     = {1.0f, 0.52f, 0.14f, 0.92f};
        emitter.endColor       = {0.14f, 0.14f, 0.14f, 0.0f};
        emitter.startSize      = {0.55f * s, 0.55f * s};
        emitter.endSize        = {2.2f * s, 2.2f * s};
        emitter.spinSpeed      = 1.2f;
        emitter.alignment      = ParticleAlignment::CameraBillboard;

        const Components::TransformComponent tf {.position = config.origin + normal * (0.25f * s)};
        const auto                           mat = tf.GetLocalMatrix();
        out.smokeEmitter                         = entities->Spawn(
            tf,
            Components::WorldTransformComponent {.world = mat, .previous = mat},
            Components::ParticleEmitterComponent {
                .params         = emitter,
                .textureAsset   = smokeTex,
                .maxParticles   = heavy ? 256u : 128u,
                .active         = true,
                .attachToCamera = false,
                .additive       = false,
            },
            Components::LifespanComponent {
                .remaining = config.smokeDuration,
                .total     = config.smokeDuration,
                .fadeLight = false,
            }
        );
        if (out.smokeEmitter == Entity {}) {
            Rollback(*entities, out);
            return COM::Error::AllocationFailed;
        }
    }

    // 3. Cached primitive mesh-particle debris emitter, lease-bound to entity lifetime.
    const PrimitiveRecipe debrisRecipe = PrimitiveRecipe::Box(
        FVec3 {0.12f * s, 0.08f * s, 0.10f * s}, FVec4 {0.32f, 0.28f, 0.24f, 1.0f}
    );
    MaterialConfig debrisMaterial = MaterialConfig::Basic();
    debrisMaterial.roughness      = 0.92f;
    debrisMaterial.metallic       = 0.05f;

    if (config.debrisDuration > 0.0f) {
        const auto acquired = PrimitiveResources::Acquire(cache, debrisRecipe, debrisMaterial, false);
        if (!acquired.HasValue()) {
            Rollback(*entities, out);
            return acquired.Error();
        }
        Particles::MeshEmitter meshParams {};
        meshParams.gravity     = {0.0f, -14.0f, 0.0f};
        meshParams.drag        = 0.15f;
        meshParams.spawnRadius = 0.25f * s;
        meshParams.initVelMin  = {-8.0f * s, 4.0f * s, -8.0f * s};
        meshParams.initVelMax  = {8.0f * s, 14.0f * s, 8.0f * s};
        meshParams.lifetimeMin = std::min(config.debrisDuration * 0.5f, 0.7f);
        meshParams.lifetimeMax = config.debrisDuration;
        meshParams.scaleMin    = 0.5f;
        meshParams.scaleMax    = 1.25f;

        const Components::TransformComponent tf {.position = config.origin + normal * (0.2f * s)};
        const auto                           mat = tf.GetLocalMatrix();
        out.debrisEmitter                        = entities->Spawn(
            tf,
            Components::WorldTransformComponent {.world = mat, .previous = mat},
            Components::MeshParticleEmitterComponent {
                .buffers       = acquired.Value().buffers,
                .materialAsset = acquired.Value().material,
                .maxParticles  = heavy ? 64u : 40u,
                .active        = true,
                .params        = meshParams,
            },
            Components::LifespanComponent {
                .remaining = config.debrisDuration,
                .total     = config.debrisDuration,
                .fadeLight = false,
            }
        );
        if (out.debrisEmitter == Entity {} ||
            !cache.BindEntity(out.debrisEmitter, acquired.Value().meshKey, acquired.Value().material).HasValue()) {
            cache.ReleaseMesh(acquired.Value().meshKey);
            cache.ReleaseMaterial(acquired.Value().material);
            Rollback(*entities, out);
            return COM::Error::AllocationFailed;
        }
    }

    // 4. Optional colliding dynamic debris chunks via PrimitiveResources::Spawn.
    const uint32_t chunkCount = std::min<uint32_t>(config.physicalDebrisCount, static_cast<uint32_t>(kMaxPhysicalDebris));
    if (chunkCount > 0 && config.debrisDuration > 0.0f) {
        const FVec3 helper  = std::abs(normal.y) < 0.9f ? FVec3 {0.0f, 1.0f, 0.0f} : FVec3 {1.0f, 0.0f, 0.0f};
        const FVec3 right   = Cross(normal, helper).Normalized();
        const FVec3 forward = Cross(normal, right).Normalized();
        uint32_t    rng     = config.seed != 0 ? config.seed : 1u;

        for (uint32_t i = 0; i < chunkCount; ++i) {
            const float angle = (static_cast<float>(i) + NextUnit(rng)) * (6.2831853f / static_cast<float>(chunkCount));
            const float speed = (5.0f + 7.0f * NextUnit(rng)) * s;
            const float lift  = (0.45f + 0.55f * NextUnit(rng));
            const FVec3 dir   = (right * std::cos(angle) + forward * std::sin(angle) + normal * lift).Normalized();
            const Physics::Pose pose {
                .position = (config.origin + normal * (0.35f * s) + dir * (0.25f * s)).Cast<double>(),
            };
            const Physics::DynamicMotion motion {.velocity = dir * speed};
            const Entity chunk = PrimitiveResources::Spawn(
                engine, cache, debrisRecipe, pose, debrisMaterial, SpawnBody::Dynamic, motion
            );
            if (chunk == Entity {}) {
                Rollback(*entities, out);
                return COM::Error::AllocationFailed;
            }
            out.physicalDebris[out.physicalDebrisCount++] = chunk;
            if (entities->Attach(
                    chunk,
                    Components::LifespanComponent {
                        .remaining = config.debrisDuration,
                        .total     = config.debrisDuration,
                        .fadeLight = false,
                    }
                ) == nullptr) {
                Rollback(*entities, out);
                return COM::Error::AllocationFailed;
            }
        }
    }

    // 5. Auto-despawning crater decal oriented along the surface normal (+Z projects).
    if (config.spawnCrater && config.craterDuration > 0.0f) {
        const Physics::Pose decalPose {
            .position = config.origin.Cast<double>(),
            .rotation = FromTo(FVec3 {0.0f, 0.0f, 1.0f}, normal),
            .scale    = FVec3 {2.4f * s, 2.4f * s, 0.6f * s},
        };
        out.crater = PrimitiveResources::SpawnDecal(
            engine,
            Components::DecalComponent {
                .albedoMap = craterTex,
                .normalMap = {},
                .roughness = 0.95f,
                .metallic  = 0.0f,
            },
            decalPose,
            config.craterDuration
        );
        if (out.crater == Entity {}) {
            Rollback(*entities, out);
            return COM::Error::AllocationFailed;
        }
    }

    // 6. One-shot 3D audio event.
    if (config.postAudio) {
        if (auto* audio = engine.Audio()) {
            audio->PostEvent(AudioEvent {
                .type     = AudioEventType::OneShot3D,
                .clip     = kExplosionClip,
                .position = config.origin,
                .volume   = heavy ? 1.0f : 0.85f,
            });
        }
    }

    return out;
}

} // namespace ZHLN::VFX
