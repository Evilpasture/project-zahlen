// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Zahlen/Core/Hash.hpp>
#include <Zahlen/Core/Platform.hpp>
#include <Zahlen/Core/Reflection/Enums.hpp>
#include <Zahlen/Core/ResourceID.hpp>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string_view>
#include <type_traits>
#include <utility>

namespace ZHLN {

class AudioContext;

struct VoiceTag {
  private:
    friend class AudioContext;
    template <typename T>
    [[nodiscard]] static constexpr auto Raw(T id) noexcept -> uint64_t {
        return id._raw;
    }
};
using VoiceID = ResourceID<VoiceTag, 0>;
static_assert(sizeof(VoiceID) == 8 && std::is_standard_layout_v<VoiceID> && std::is_trivially_copyable_v<VoiceID>);

struct AudioClipTag {};
using AudioClipID = ResourceID<AudioClipTag, 0>;
static_assert(sizeof(AudioClipID) == 8 && std::is_standard_layout_v<AudioClipID> && std::is_trivially_copyable_v<AudioClipID>);

[[nodiscard]] constexpr auto HashAudioClipID(std::string_view name) noexcept -> AudioClipID {
    return AudioClipID {Hash64(name)};
}

enum class AudioBus : uint8_t {
    Master   = 0,
    Music    = 1,
    SFX      = 2,
    Dialogue = 3,
    Ambient  = 4,
    UI       = 5,
};
inline constexpr size_t kAudioBusCount  = 6;
inline constexpr size_t kMaxAudioBuses  = 16;

struct AudioBusID {
    // 0 is the universal invalid sentinel; valid bus slots [0, kMaxAudioBuses)
    // are stored as slot + 1.
    uint8_t value = 0;

    constexpr AudioBusID() noexcept = default;
    // Implicit from built-in AudioBus so callers can pass AudioBus::Music / AudioBus::SFX directly.
    constexpr AudioBusID(AudioBus builtin) noexcept
        : value(static_cast<uint8_t>(std::to_underlying(builtin) + 1u)) {}
    explicit constexpr AudioBusID(uint8_t slotIndex) noexcept
        : value(slotIndex < kMaxAudioBuses ? static_cast<uint8_t>(slotIndex + 1u) : 0u) {}

    [[nodiscard]] constexpr auto IsValid() const noexcept -> bool { return value != 0 && value <= kMaxAudioBuses; }
    [[nodiscard]] constexpr explicit operator bool() const noexcept { return IsValid(); }
    [[nodiscard]] constexpr auto SlotIndex() const noexcept -> size_t { return static_cast<size_t>(value - 1u); }
    constexpr auto               operator<=>(const AudioBusID&) const noexcept = default;
};
static_assert(std::is_standard_layout_v<AudioBusID> && std::is_trivially_copyable_v<AudioBusID>);

enum class AudioAttenuationModel : uint8_t {
    None            = 0,
    Linear          = 1,
    InverseDistance = 2,
    Logarithmic     = 3,
    Exponential     = 4,
};
inline constexpr size_t kAudioAttenuationModelCount = 5;

enum class AudioPlaybackMode : uint8_t {
    Decompressed = 0,
    Streamed     = 1,
};
inline constexpr size_t kAudioPlaybackModeCount = 2;

enum class AudioReverbPreset : uint8_t {
    Disabled   = 0,
    SmallRoom  = 1,
    MediumHall = 2,
    Cathedral  = 3,
    Cavern     = 4,
};
inline constexpr size_t kAudioReverbPresetCount = 5;

enum class AudioWaveformType : uint8_t {
    Sine     = 0,
    Square   = 1,
    Triangle = 2,
    Sawtooth = 3,
};
inline constexpr size_t kAudioWaveformTypeCount = 4;

enum class AudioFilterType : uint8_t {
    LowPass  = 0,
    BandPass = 1,
    HighPass = 2,
};
inline constexpr size_t kAudioFilterTypeCount = 3;

enum class AudioNoiseType : uint8_t {
    White    = 0,
    Pink     = 1,
    Brownian = 2,
};
inline constexpr size_t kAudioNoiseTypeCount = 3;

#if ZHLN_REFLECTION_AVAILABLE
static_assert(Reflect::EnumCount<AudioBus>() == kAudioBusCount);
static_assert(Reflect::EnumCount<AudioAttenuationModel>() == kAudioAttenuationModelCount);
static_assert(Reflect::EnumCount<AudioPlaybackMode>() == kAudioPlaybackModeCount);
static_assert(Reflect::EnumCount<AudioReverbPreset>() == kAudioReverbPresetCount);
static_assert(Reflect::EnumCount<AudioWaveformType>() == kAudioWaveformTypeCount);
static_assert(Reflect::EnumCount<AudioFilterType>() == kAudioFilterTypeCount);
static_assert(Reflect::EnumCount<AudioNoiseType>() == kAudioNoiseTypeCount);
#endif

namespace Audio {

struct Attenuation {
    AudioAttenuationModel model                        = AudioAttenuationModel::InverseDistance;
    float                 minDistance                  = 1.0f;
    float                 maxDistance                  = 100.0f;
    float                 rolloff                      = 1.0f;
    float                 minGain                      = 0.0f;
    float                 maxGain                      = 1.0f;
    float                 coneInnerAngleRadians        = 6.283185307f;
    float                 coneOuterAngleRadians        = 6.283185307f;
    float                 coneOuterGain                = 0.0f;
    float                 directionalAttenuationFactor = 1.0f;
    float                 dopplerFactor                = 1.0f;

    constexpr auto operator==(const Attenuation&) const noexcept -> bool = default;
};
static_assert(std::is_trivially_copyable_v<Attenuation>);

struct Occlusion {
    float occlusion         = 0.0f;     // [0..1]: 0 = unobstructed, 1 = fully occluded
    float directGainFloor   = 0.25f;    // Direct-path linear gain floor at occlusion = 1.0
    float minLowPassCutoff  = 450.0f;   // Low-pass cutoff (Hz) at occlusion = 1.0
    float openLowPassCutoff = 20000.0f; // Low-pass cutoff (Hz) at occlusion = 0.0

    constexpr auto operator==(const Occlusion&) const noexcept -> bool = default;
};
static_assert(std::is_trivially_copyable_v<Occlusion>);

} // namespace Audio

struct AudioReverbConfig {
    bool  enabled    = false;
    float roomSize   = 0.55f; // [0..1] comb feedback / RT60 scale
    float damping    = 0.45f; // [0..1] high-frequency absorption in comb loops
    float width      = 1.0f;  // [0..1] stereo decorrelation spread
    float wetGain    = 0.35f; // [0..2] master wet return gain into Master bus
    float preDelayMs = 15.0f; // [0..100] pre-delay before late reflections

    constexpr auto operator==(const AudioReverbConfig&) const noexcept -> bool = default;

    [[nodiscard]] static constexpr auto FromPreset(AudioReverbPreset preset) noexcept -> AudioReverbConfig {
        switch (preset) {
            case AudioReverbPreset::Disabled:
                return AudioReverbConfig {.enabled = false, .roomSize = 0.0f, .damping = 0.5f, .width = 1.0f, .wetGain = 0.0f, .preDelayMs = 0.0f};
            case AudioReverbPreset::SmallRoom:
                return AudioReverbConfig {.enabled = true, .roomSize = 0.32f, .damping = 0.60f, .width = 0.75f, .wetGain = 0.22f, .preDelayMs = 6.0f};
            case AudioReverbPreset::MediumHall:
                return AudioReverbConfig {.enabled = true, .roomSize = 0.62f, .damping = 0.42f, .width = 0.95f, .wetGain = 0.36f, .preDelayMs = 18.0f};
            case AudioReverbPreset::Cathedral:
                return AudioReverbConfig {.enabled = true, .roomSize = 0.88f, .damping = 0.28f, .width = 1.0f, .wetGain = 0.52f, .preDelayMs = 34.0f};
            case AudioReverbPreset::Cavern:
                return AudioReverbConfig {.enabled = true, .roomSize = 0.93f, .damping = 0.18f, .width = 1.0f, .wetGain = 0.60f, .preDelayMs = 48.0f};
        }
        return AudioReverbConfig {};
    }
};
static_assert(std::is_trivially_copyable_v<AudioReverbConfig>);

} // namespace ZHLN

template <>
struct std::hash<ZHLN::AudioBusID> {
    [[nodiscard]] constexpr auto operator()(ZHLN::AudioBusID id) const noexcept -> std::size_t {
        return std::hash<uint8_t> {}(id.value);
    }
};
