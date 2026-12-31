// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "CombatFX.hpp"

#include <Zahlen/Audio/Values.hpp>
#include <Zahlen/COM/IAudioDevice.hpp>
#include <Zahlen/Math/Quat.hpp>
#include <Zahlen/Render/PrimitiveResources.hpp>
#include <Zahlen/Render/Components.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace ZHLN::VFX {
namespace {

constexpr uint32_t kDecalTexSize = 32;
constexpr float    kImpactLife   = 15.0f;

[[nodiscard]] bool IsFiniteVec(FVec3 v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

[[nodiscard]] bool IsFiniteVec(DVec3 v) noexcept {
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

struct SurfaceStyle {
    float decalSize  = 0.20f;
    float roughness  = 0.88f;
    float metallic   = 0.0f;
    FVec4 sparkStart {1.0f, 0.86f, 0.45f, 1.0f};
    FVec4 sparkEnd {1.0f, 0.42f, 0.10f, 0.0f};
    int   sparkCount = 6;
};

[[nodiscard]] SurfaceStyle StyleForSurface(SurfaceType surface) noexcept {
    switch (surface) {
        case SurfaceType::Metal:
            return {.decalSize = 0.14f, .roughness = 0.35f, .metallic = 0.85f, .sparkStart = {1.0f, 0.96f, 0.72f, 1.0f}, .sparkEnd = {1.0f, 0.52f, 0.12f, 0.0f}, .sparkCount = 10};
        case SurfaceType::Wood:
            return {.decalSize = 0.22f, .roughness = 0.90f, .metallic = 0.0f, .sparkStart = {0.72f, 0.52f, 0.32f, 0.95f}, .sparkEnd = {0.42f, 0.28f, 0.16f, 0.0f}, .sparkCount = 6};
        case SurfaceType::Dirt:
            return {.decalSize = 0.28f, .roughness = 0.96f, .metallic = 0.0f, .sparkStart = {0.58f, 0.48f, 0.36f, 0.90f}, .sparkEnd = {0.35f, 0.28f, 0.20f, 0.0f}, .sparkCount = 7};
        case SurfaceType::Organic:
            return {.decalSize = 0.20f, .roughness = 0.45f, .metallic = 0.0f, .sparkStart = {0.62f, 0.10f, 0.10f, 0.95f}, .sparkEnd = {0.28f, 0.04f, 0.04f, 0.0f}, .sparkCount = 5};
        case SurfaceType::Concrete:
        default:
            return {.decalSize = 0.20f, .roughness = 0.92f, .metallic = 0.0f, .sparkStart = {0.95f, 0.88f, 0.72f, 1.0f}, .sparkEnd = {0.55f, 0.52f, 0.48f, 0.0f}, .sparkCount = 7};
    }
}

[[nodiscard]] std::vector<uint8_t> BuildBulletHolePixels() {
    std::vector<uint8_t> pixels(static_cast<size_t>(kDecalTexSize) * kDecalTexSize * 4u);
    for (uint32_t y = 0; y < kDecalTexSize; ++y) {
        const float ny = (static_cast<float>(y) + 0.5f) / static_cast<float>(kDecalTexSize) * 2.0f - 1.0f;
        for (uint32_t x = 0; x < kDecalTexSize; ++x) {
            const float   nx    = (static_cast<float>(x) + 0.5f) / static_cast<float>(kDecalTexSize) * 2.0f - 1.0f;
            const float   r     = std::sqrt(nx * nx + ny * ny);
            const float   core  = r < 0.36f ? 0.04f : (0.14f + 0.24f * std::clamp((r - 0.36f) / 0.5f, 0.0f, 1.0f));
            const float   edge  = std::clamp(1.0f - r, 0.0f, 1.0f);
            const float   alpha = edge * edge * (3.0f - 2.0f * edge);
            const uint8_t shade = ToByte(core);
            const size_t  idx   = (static_cast<size_t>(y) * kDecalTexSize + x) * 4u;
            pixels[idx + 0]     = shade;
            pixels[idx + 1]     = shade;
            pixels[idx + 2]     = shade;
            pixels[idx + 3]     = ToByte(alpha);
        }
    }
    return pixels;
}

} // namespace

auto AcquireImpactTextures(ITextureCache& textures) -> COM::Result<ImpactTextures> {
    const Extent2D extent {.width = kDecalTexSize, .height = kDecalTexSize};
    const auto     pixels = BuildBulletHolePixels();
    const auto     albedo = textures.AcquireTexture(
        COM::StringView(kBulletHoleAlbedoName), extent, pixels, TextureFormat::RGBA8_SRGB, MipMode::Single
    );
    if (!albedo.HasValue()) return albedo.Error();
    return ImpactTextures {.albedo = albedo.Value()};
}

void ReleaseImpactTextures(ITextureCache& textures, ImpactTextures ids) noexcept {
    if (ids.albedo.IsValid()) textures.ReleaseTexture(ids.albedo);
}

void SpawnBulletImpact(
    IEngine& engine,
    ITextureCache& textures,
    const COM::Option<RaycastResult>& hit,
    SurfaceType surface
) noexcept {
    if (!hit.HasValue() || !IsFiniteVec(hit->position) || !IsFiniteVec(hit->normal)) return;
    const FVec3        normal = hit->normal.LengthSquared() > 1e-6f ? hit->normal.Normalized() : FVec3 {0.0f, 1.0f, 0.0f};
    const SurfaceStyle style  = StyleForSurface(surface);

    TextureID albedo {};
    if (const auto found = textures.Find(COM::StringView(kBulletHoleAlbedoName)); found.HasValue()) {
        albedo = found.Value();
    }

    const Physics::Pose decalPose {
        .position = hit->position,
        .rotation = FromTo(FVec3 {0.0f, 0.0f, 1.0f}, normal),
        .scale    = FVec3 {style.decalSize, style.decalSize, 0.12f},
    };
    (void)PrimitiveResources::SpawnDecal(
        engine,
        Components::DecalComponent {
            .albedoMap = albedo,
            .normalMap = {},
            .roughness = style.roughness,
            .metallic  = style.metallic,
        },
        decalPose,
        kImpactLife
    );

    if (auto* debug = engine.ImmediateDraw()) {
        const FVec3 origin  = hit->position.Cast<float>() + normal * 0.01f;
        const FVec3 helper  = std::abs(normal.y) < 0.9f ? FVec3 {0.0f, 1.0f, 0.0f} : FVec3 {1.0f, 0.0f, 0.0f};
        const FVec3 right   = Cross(normal, helper).Normalized();
        const FVec3 forward = Cross(normal, right).Normalized();
        uint32_t    rng     = static_cast<uint32_t>(std::llround(hit->position.x * 100.0)) * 73856093u ^
                       static_cast<uint32_t>(std::llround(hit->position.y * 100.0)) * 19349663u ^
                       static_cast<uint32_t>(std::llround(hit->position.z * 100.0)) * 83492791u ^
                       (static_cast<uint32_t>(surface) + 1u);
        for (int i = 0; i < style.sparkCount; ++i) {
            const float angle = NextUnit(rng) * 6.2831853f;
            const float lift  = 0.25f + 0.75f * NextUnit(rng);
            const float len   = 0.18f + 0.34f * NextUnit(rng);
            const FVec3 dir   = (right * std::cos(angle) + forward * std::sin(angle) + normal * lift).Normalized();
            debug->AddLine(origin, origin + dir * len, style.sparkStart, style.sparkEnd);
        }
    }

    if (auto* audio = engine.Audio()) {
        audio->PostEvent(AudioEvent {
            .type     = AudioEventType::OneShot3D,
            .clip     = AudioClipForSurface(surface),
            .position = hit->position.Cast<float>(),
            .volume   = 0.8f,
        });
    }
}

void EmitTracer(IImmediateDraw& debugDraw, FVec3 start, FVec3 end, FVec4 colorStart, FVec4 colorEnd) noexcept {
    if (!IsFiniteVec(start) || !IsFiniteVec(end)) return;
    debugDraw.AddLine(start, end, colorStart, colorEnd);
}

} // namespace ZHLN::VFX
