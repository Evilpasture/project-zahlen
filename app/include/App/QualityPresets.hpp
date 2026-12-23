// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Quality presets are APPLICATION POLICY. The engine is deliberately agnostic
// about how settings were chosen -- a config file, a launcher dropdown, a
// benchmark or a hardcoded default all look identical to it. It offers one
// sink, IGraphicsDevice::ApplySettings, and nothing more.
//
// This header lives in the app layer so core and the renderer cannot depend
// on it. Presets are sparse SettingGroup types built from ZHLN::Render::* field
// wrappers and passed straight into ApplySettings(...) alongside overrides.

#include <Zahlen/COM/GraphicsTypes.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <span>

namespace ZHLN {

namespace Render::Presets {

using Low = SettingGroup<
    QualityPreset {QualityLevel::Low},
    AA::Mode {AAMode::FXAA},
    Shadows::Resolution {1024u},
    Post::GiSamples {4},
    Post::EnableSSR {0},
    RT::Reflections {false},
    RT::ShadowSamples {1u},
    RT::ReflectionSamples {1u},
    RT::DenoiserPasses {0u},
    RT::MaxBounces {1u},
    RT::Shadows {false},
    RT::DiffuseGI {false}
>;

using Medium = SettingGroup<
    QualityPreset {QualityLevel::Medium},
    AA::Mode {AAMode::SMAA},
    Shadows::Resolution {2048u},
    Post::GiSamples {8},
    Post::EnableSSR {1},
    RT::Reflections {false},
    RT::ShadowSamples {1u},
    RT::ReflectionSamples {1u},
    RT::DenoiserPasses {1u},
    RT::MaxBounces {1u},
    RT::Shadows {true},
    RT::DiffuseGI {false}
>;

using High = SettingGroup<
    QualityPreset {QualityLevel::High},
    AA::Mode {AAMode::SMAA},
    Shadows::Resolution {2048u},
    Post::GiSamples {8},
    Post::EnableSSR {1},
    RT::Reflections {true},
    RT::ShadowSamples {1u},
    RT::ReflectionSamples {1u},
    RT::DenoiserPasses {2u},
    RT::MaxBounces {1u},
    RT::Shadows {true},
    RT::DiffuseGI {true}
>;

using Ultra = SettingGroup<
    QualityPreset {QualityLevel::Ultra},
    AA::Mode {AAMode::SMAA},
    Shadows::Resolution {4096u},
    Post::GiSamples {16},
    Post::EnableSSR {1},
    RT::Reflections {true},
    RT::ShadowSamples {2u},
    RT::ReflectionSamples {2u},
    RT::DenoiserPasses {3u},
    RT::MaxBounces {2u},
    RT::Shadows {true},
    RT::DiffuseGI {true},
    RT::AlphaTestingInBVH {true}
>;

} // namespace Render::Presets

// Runtime wrapper for passing a dynamic QualityLevel directly into
// ApplySettings(...), SignatureOf(...), or DetectPreset(...).
struct QualityTier {
    QualityLevel level = QualityLevel::Custom;

    [[nodiscard]] constexpr operator std::span<const SettingEntry>() const noexcept {
        switch (level) {
            case QualityLevel::Low:    return Render::Presets::Low::kEntries;
            case QualityLevel::Medium: return Render::Presets::Medium::kEntries;
            case QualityLevel::High:   return Render::Presets::High::kEntries;
            case QualityLevel::Ultra:  return Render::Presets::Ultra::kEntries;
            case QualityLevel::Custom: return {};
        }
        return {};
    }
};

struct QualitySignature {
    AAMode   antiAliasMode       = AAMode::SMAA;
    uint32_t shadowResolution    = 2048;
    uint32_t giSamples           = 8;
    int      enableSSR           = 0;
    bool     rtReflections       = false;
    bool     rtDiffuseGI         = false;
    uint32_t rtShadowSamples     = 1;
    uint32_t rtReflectionSamples = 1;
    uint32_t rtDenoiserPasses    = 2;
    uint32_t rtMaxBounces        = 1;

    auto operator==(const QualitySignature&) const noexcept -> bool = default;
};

[[nodiscard]] constexpr auto SignatureOf(std::span<const SettingEntry> entries) noexcept -> QualitySignature {
    QualitySignature sig {};
    for (const SettingEntry& entry : entries) {
        const uint64_t hash = entry.keyHash != 0
                                  ? entry.keyHash
                                  : Hash64(std::string_view(entry.key.data, entry.key.size));
        if (hash == Hash64(Render::AA::Mode::kKeyView)) {
            if (const auto v = Render::UnpackValue<AAMode>(entry)) sig.antiAliasMode = *v;
        } else if (hash == Hash64(Render::Shadows::Resolution::kKeyView)) {
            if (const auto v = Render::UnpackValue<uint32_t>(entry)) sig.shadowResolution = *v;
        } else if (hash == Hash64(Render::Post::GiSamples::kKeyView)) {
            if (const auto v = Render::UnpackValue<int32_t>(entry)) sig.giSamples = static_cast<uint32_t>(*v);
        } else if (hash == Hash64(Render::Post::EnableSSR::kKeyView)) {
            if (const auto v = Render::UnpackValue<int32_t>(entry)) sig.enableSSR = *v;
        } else if (hash == Hash64(Render::RT::Reflections::kKeyView)) {
            if (const auto v = Render::UnpackValue<bool>(entry)) sig.rtReflections = *v;
        } else if (hash == Hash64(Render::RT::DiffuseGI::kKeyView)) {
            if (const auto v = Render::UnpackValue<bool>(entry)) sig.rtDiffuseGI = *v;
        } else if (hash == Hash64(Render::RT::ShadowSamples::kKeyView)) {
            if (const auto v = Render::UnpackValue<uint32_t>(entry)) sig.rtShadowSamples = *v;
        } else if (hash == Hash64(Render::RT::ReflectionSamples::kKeyView)) {
            if (const auto v = Render::UnpackValue<uint32_t>(entry)) sig.rtReflectionSamples = *v;
        } else if (hash == Hash64(Render::RT::DenoiserPasses::kKeyView)) {
            if (const auto v = Render::UnpackValue<uint32_t>(entry)) sig.rtDenoiserPasses = *v;
        } else if (hash == Hash64(Render::RT::MaxBounces::kKeyView)) {
            if (const auto v = Render::UnpackValue<uint32_t>(entry)) sig.rtMaxBounces = *v;
        }
    }
    return sig;
}

[[nodiscard]] inline auto SignatureOf(const IGraphicsDevice& gfx) noexcept -> QualitySignature {
    QualitySignature sig {};
    if (const auto v = gfx.GetSetting<Render::AA::Mode>()) sig.antiAliasMode = *v;
    if (const auto v = gfx.GetSetting<Render::Shadows::Resolution>()) sig.shadowResolution = *v;
    if (const auto v = gfx.GetSetting<Render::Post::GiSamples>()) sig.giSamples = static_cast<uint32_t>(*v);
    if (const auto v = gfx.GetSetting<Render::Post::EnableSSR>()) sig.enableSSR = *v;
    if (const auto v = gfx.GetSetting<Render::RT::Reflections>()) sig.rtReflections = *v;
    if (const auto v = gfx.GetSetting<Render::RT::DiffuseGI>()) sig.rtDiffuseGI = *v;
    if (const auto v = gfx.GetSetting<Render::RT::ShadowSamples>()) sig.rtShadowSamples = *v;
    if (const auto v = gfx.GetSetting<Render::RT::ReflectionSamples>()) sig.rtReflectionSamples = *v;
    if (const auto v = gfx.GetSetting<Render::RT::DenoiserPasses>()) sig.rtDenoiserPasses = *v;
    if (const auto v = gfx.GetSetting<Render::RT::MaxBounces>()) sig.rtMaxBounces = *v;
    return sig;
}

[[nodiscard]] constexpr auto DetectPreset(const QualitySignature& current) noexcept -> QualityLevel {
    for (const QualityLevel tier : {QualityLevel::Low, QualityLevel::Medium, QualityLevel::High, QualityLevel::Ultra}) {
        if (SignatureOf(QualityTier {tier}) == current) {
            return tier;
        }
    }
    return QualityLevel::Custom;
}

[[nodiscard]] constexpr auto DetectPreset(std::span<const SettingEntry> entries) noexcept -> QualityLevel {
    return DetectPreset(SignatureOf(entries));
}

[[nodiscard]] inline auto DetectPreset(const IGraphicsDevice& gfx) noexcept -> QualityLevel {
    return DetectPreset(SignatureOf(gfx));
}

static_assert(DetectPreset(QualitySignature {}) == QualityLevel::Custom);
static_assert(DetectPreset(Render::Presets::Low {}) == QualityLevel::Low);
static_assert(DetectPreset(Render::Presets::Medium {}) == QualityLevel::Medium);
static_assert(DetectPreset(Render::Presets::High {}) == QualityLevel::High);
static_assert(DetectPreset(Render::Presets::Ultra {}) == QualityLevel::Ultra);
static_assert(DetectPreset(QualityTier {QualityLevel::Custom}) == QualityLevel::Custom);

} // namespace ZHLN
