// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Zahlen/Audio/Types.hpp>
#include <Zahlen/COM/IImmediateDraw.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/ITextureCache.hpp>
#include <Zahlen/Core/COM/Types.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/Math/Vec4.hpp>
#include <Zahlen/Physics/Values.hpp>
#include <Zahlen/Render/IDs.hpp>
#include <cstdint>
#include <string_view>
#include <type_traits>

namespace ZHLN::VFX {

using Physics::RaycastResult;

inline constexpr std::string_view kBulletHoleAlbedoName = "vfx/bullet_hole_albedo";

enum class SurfaceType : uint8_t {
    Concrete = 0,
    Metal    = 1,
    Wood     = 2,
    Dirt     = 3,
    Organic  = 4,
};

struct ImpactTextures {
    TextureID albedo {};
};

static_assert(std::is_standard_layout_v<ImpactTextures> && std::is_trivially_copyable_v<ImpactTextures>);

// Acquires the shared procedural impact decal texture once through ITextureCache.
// Balance with one call to ReleaseImpactTextures at layer shutdown.
[[nodiscard]] auto AcquireImpactTextures(ITextureCache& textures) -> COM::Result<ImpactTextures>;

void ReleaseImpactTextures(ITextureCache& textures, ImpactTextures ids) noexcept;

// Returns the deterministic AudioClipID posted for a bullet impact on surface.
[[nodiscard]] constexpr auto AudioClipForSurface(SurfaceType surface) noexcept -> AudioClipID {
    switch (surface) {
        case SurfaceType::Metal: return HashAudioClipID("vfx/impact_metal");
        case SurfaceType::Wood: return HashAudioClipID("vfx/impact_wood");
        case SurfaceType::Dirt: return HashAudioClipID("vfx/impact_dirt");
        case SurfaceType::Organic: return HashAudioClipID("vfx/impact_organic");
        case SurfaceType::Concrete:
        default: return HashAudioClipID("vfx/impact_concrete");
    }
}

// Stateless bullet impact helper: spawns one auto-despawning decal oriented to
// hit.normal, emits hemisphere spark segments through IImmediateDraw::AddLine, and
// posts one OneShot3D AudioEvent. Resolves kBulletHoleAlbedoName non-retainingly
// via ITextureCache::Find so repeated calls never accumulate refcounts.
void SpawnBulletImpact(
    IEngine& engine,
    ITextureCache& textures,
    const COM::Option<RaycastResult>& hit,
    SurfaceType surface = SurfaceType::Concrete
) noexcept;

// Emits a single per-frame tracer line segment via IImmediateDraw::AddLine.
// Silently ignores non-finite endpoints.
void EmitTracer(
    IImmediateDraw& debugDraw,
    FVec3 start,
    FVec3 end,
    FVec4 colorStart = {1.0f, 0.92f, 0.65f, 1.0f},
    FVec4 colorEnd   = {1.0f, 0.55f, 0.15f, 0.0f}
) noexcept;

} // namespace ZHLN::VFX
