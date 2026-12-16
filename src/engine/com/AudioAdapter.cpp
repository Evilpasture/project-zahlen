// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "EngineCOM.hpp"

#include <audio/Audio.hpp>

#include <cstddef>
#include <cstdint>
#include <span>

namespace ZHLN::COM {

// ------------------------------------------------------------ IAudioDevice
bool EngineCOM::Initialized() const noexcept {
    return Sound().IsInitialized();
}

void EngineCOM::PostEvent(const ChainInNode* eventChain) noexcept {
    if (eventChain == nullptr) return;

    std::optional<AudioEvent> evt;
    const Result<void>        chainRes =
        DispatchInChain<AudioEvent>(eventChain, [&](const AudioEvent& inEvent) -> Result<void> {
            evt = inEvent;
            return Success;
        });
    if (!chainRes.HasValue() || !evt.has_value()) return;

    Sound().PostEvent(*evt);
}

Result<VoiceID> EngineCOM::CreateVoice(Span<const uint8_t> encodedBytes, const ChainInNode* voiceChain) noexcept {
    if (!Valid(encodedBytes) || encodedBytes.size == 0) return Error::InvalidArgument;
    Audio::Voice desc {};
    if (voiceChain != nullptr) {
        const Result<void> chainRes =
            DispatchInChain<Audio::Voice>(voiceChain, [&](const Audio::Voice& inDesc) -> Result<void> {
                desc = inDesc;
                return Success;
            });
        if (!chainRes.HasValue()) return ToComError(chainRes.Error());
    }
    const VoiceID created = Sound().CreateVoice(std::span<const uint8_t>(encodedBytes.data, encodedBytes.size), desc);
    if (!created.IsValid()) return Error::AllocationFailed;
    return created;
}

void EngineCOM::CacheClip(AudioClipID clipId, Span<const std::byte> encodedBytes, AudioPlaybackMode mode) noexcept {
    if (encodedBytes.data == nullptr || encodedBytes.size == 0) {
        return;
    }
    Sound().CacheClip(clipId, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(encodedBytes.data), encodedBytes.size), mode);
}

void EngineCOM::ReleaseClip(AudioClipID clipId) noexcept {
    Sound().ReleaseClip(clipId);
}

void EngineCOM::ClearClips() noexcept {
    Sound().ClearClips();
}

bool EngineCOM::HasClip(AudioClipID clipId) const noexcept {
    return Sound().HasClip(clipId);
}

void EngineCOM::PlayVoice(VoiceID voice) noexcept {
    Sound().PlayVoice(voice);
}

void EngineCOM::StopVoice(VoiceID voice, float fadeOutSeconds) noexcept {
    Sound().StopVoice(voice, fadeOutSeconds);
}

bool EngineCOM::IsVoiceValid(VoiceID voice) const noexcept {
    return Sound().IsVoiceValid(voice);
}

void EngineCOM::SetVoiceVolume(VoiceID voice, float volume) noexcept {
    Sound().SetVoiceVolume(voice, volume);
}

void EngineCOM::SetVoiceLooping(VoiceID voice, bool looping) noexcept {
    Sound().SetVoiceLooping(voice, looping);
}

void EngineCOM::SetVoicePosition(VoiceID voice, FVec3 position) noexcept {
    Sound().SetVoicePosition(voice, position);
}

} // namespace ZHLN::COM
