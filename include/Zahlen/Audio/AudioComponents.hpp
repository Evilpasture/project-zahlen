// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Audio-owned scene components.
//
// A source holds the clip and playback state the audio device mixes; a listener
// holds the pose the mixer reads. Both are PODs, so a test can build a scene's
// audio without starting a device.

#include <Zahlen/Audio/AudioTypes.hpp>
#include <Zahlen/Asset/AssetID.hpp>
#include <Zahlen/ECS/Entity.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <cstdint>
#include <type_traits>

namespace ZHLN {
struct AudioComponents {

struct AudioListenerComponent {
    bool         isPrimary = true;
    ZHLN::FVec3 velocity  = {};
};
static_assert(std::is_trivially_copyable_v<AudioListenerComponent>);

struct AudioSourceComponent {
    // Which clip, not where it lives. A loader resolves a path once and caches
    // the bytes under this ID (IAudioDevice::CacheClipRaw); the mixer copies
    // nothing per play and the scene needs no filesystem to describe its audio.
    AssetID              clip {};
    float                volume        = 1.0f;
    float                pitch         = 1.0f;
    float                fadeOut       = 0.05f;
    bool                 isLooping     = false;
    bool                 isSpatialized = true;
    bool                 playOnStart   = true;
    bool                 isPaused      = false;
    AudioBusID           bus           = AudioBus::SFX;
    AudioPlaybackMode    playbackMode  = AudioPlaybackMode::Decompressed;
    float                reverbSend    = 0.0f;
    ZHLN::FVec3         velocity      = {};
    AudioAttenuationDesc attenuation {};
    AudioOcclusionDesc   occlusion {};

    VoiceID voiceID {};
};
static_assert(std::is_trivially_copyable_v<AudioSourceComponent>);

};
} // namespace ZHLN
