// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Zahlen/Audio/AudioTypes.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/ISceneResourceCache.hpp>
#include <Zahlen/COM/ITextureCache.hpp>
#include <Zahlen/Core/COM/Types.hpp>
#include <Zahlen/ECS/Entity.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/Render/RenderIDs.hpp>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <type_traits>

namespace ZHLN::VFX {

inline constexpr AudioClipID      kExplosionClip    = HashAudioClipID("vfx/explosion");
inline constexpr std::string_view kSmokeTextureName = "vfx/explosion_smoke";
inline constexpr std::string_view kCraterTextureName = "vfx/explosion_crater";
inline constexpr size_t           kMaxPhysicalDebris = 16;

enum class ExplosionKind : uint8_t {
    Standard  = 0,
    Artillery = 1,
};

struct ExplosionTextures {
    TextureID smoke {};
    TextureID crater {};
};

static_assert(std::is_standard_layout_v<ExplosionTextures> && std::is_trivially_copyable_v<ExplosionTextures>);

struct ExplosionConfig {
    FVec3             origin {};
    FVec3             normal {0.0f, 1.0f, 0.0f};
    ExplosionKind     kind                = ExplosionKind::Standard;
    float             scale               = 1.0f;
    float             flashDuration       = 0.15f;
    float             smokeDuration       = 2.5f;
    float             debrisDuration      = 2.0f;
    float             craterDuration      = 28.0f;
    uint32_t          physicalDebrisCount = 0;
    uint32_t          seed                = 1;
    bool              spawnCrater         = true;
    bool              postAudio           = true;
    ExplosionTextures textures {};
};

static_assert(std::is_standard_layout_v<ExplosionConfig> && std::is_trivially_copyable_v<ExplosionConfig>);

// Non-owning record of the ephemeral entities produced by SpawnExplosion.
// Every entity carries LifespanComponent and despawns automatically under
// TickLifespans (releasing any bound ISceneResourceCache mesh/material leases
// and physics bodies with it).
struct SpawnedExplosion {
    Entity                              flashLight {};
    Entity                              smokeEmitter {};
    Entity                              debrisEmitter {};
    Entity                              crater {};
    std::array<Entity, kMaxPhysicalDebris> physicalDebris {};
    uint32_t                            physicalDebrisCount = 0;
};

static_assert(std::is_standard_layout_v<SpawnedExplosion> && std::is_trivially_copyable_v<SpawnedExplosion>);

// Acquires the shared procedural smoke and crater textures once through
// ITextureCache (typically in a host layer's OnStart). Balance with one call to
// ReleaseExplosionTextures in OnStop so refcounts return to zero cleanly.
[[nodiscard]] auto AcquireExplosionTextures(ITextureCache& textures) -> COM::Result<ExplosionTextures>;

void ReleaseExplosionTextures(ITextureCache& textures, ExplosionTextures ids) noexcept;

// Spawns an explosion composed purely of standard ECS entities (flash point
// light, smoke ParticleEmitterComponent, MeshParticleEmitterComponent using a
// cached primitive rock recipe, optional dynamic debris via
// PrimitiveResources::Spawn, and a ground crater decal) plus one 3D audio event.
// Texture IDs left empty in config.textures are resolved non-retainingly via
// ITextureCache::Find when an ITextureCache service is registered, preventing
// per-explosion refcount leaks.
[[nodiscard]] auto SpawnExplosion(
    IEngine& engine,
    ISceneResourceCache& cache,
    const ExplosionConfig& config = {}
) -> COM::Result<SpawnedExplosion>;

} // namespace ZHLN::VFX
