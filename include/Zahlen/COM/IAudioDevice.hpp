// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/COM/IAudioDevice.hpp
//
// Audio playback as the public API sees it. Voices are addressed by ID and the
// mixing context stays inside the library; AudioEvent and Audio::Voice cross via
// reflected ChainInNode headers so descriptor evolution is layout-checked.

#include <Zahlen/Audio/AudioValues.hpp>
#include <Zahlen/COM/Types.hpp>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Core/COM/IObject.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <Zahlen/COM/IAudioPost.hpp>
#include <Zahlen/Math/Vec3.hpp>

#include <type_traits>

namespace ZHLN {

static_assert(std::is_standard_layout_v<AudioEvent> && std::is_trivially_copyable_v<AudioEvent>);
static_assert(std::is_standard_layout_v<Audio::Voice> && std::is_trivially_copyable_v<Audio::Voice>);

struct IAudioDevice : IAudioPost {
    // False on a machine with no audio device, or in a headless run. Every
    // other call below stays safe to make; they become no-ops.
    [[nodiscard]] virtual bool Initialized() const noexcept = 0;

    // Queued, not played here: the mixer drains events on its own thread.
    // Supported node: AudioEvent. No-op when uninitialized or headless.
    virtual void PostEvent(const COM::ChainInNode* eventChain) noexcept = 0;

    // Supported node: Audio::Voice (nullptr uses default Audio::Voice). Returns
    // a guaranteed-valid VoiceID on success, or Error::InvalidArgument /
    // Error::AllocationFailed on empty bytes, invalid chain, or exhausted slots.
    virtual COM::Result<VoiceID> CreateVoice(COM::Span<const uint8_t> encodedBytes, const COM::ChainInNode* voiceChain) noexcept = 0;

    // Clip cache, addressed by ID and never by path. A loader reads the bytes
    // (pak, network, literal), caches them once under an AudioClipID, and
    // everything downstream -- AudioEvent, Components::AudioSourceComponent,
    // CreateVoice(AudioClipID) -- names only that ID.
    //
    // A Decompressed clip is decoded once, inside CacheClip, into PCM the
    // mixer binds straight to a sound; a Streamed clip keeps its encoded bytes
    // and each voice decodes them itself. HasClip() is what a loader should ask
    // before reading the file at all, and it is per device, not process-global.
    virtual void CacheClip(AudioClipID clipId, COM::Span<const std::byte> encodedBytes, AudioPlaybackMode mode) noexcept = 0;
    virtual void ReleaseClip(AudioClipID clipId) noexcept                                                                 = 0;
    virtual void ClearClips() noexcept                                                                                    = 0;
    [[nodiscard]] virtual bool HasClip(AudioClipID clipId) const noexcept                                                 = 0;

    virtual void               PlayVoice(VoiceID voice) noexcept = 0;
    virtual void               StopVoice(VoiceID voice, float fadeOutSeconds) noexcept = 0;
    [[nodiscard]] virtual bool IsVoiceValid(VoiceID voice) const noexcept = 0;

    virtual void SetVoiceVolume(VoiceID voice, float volume) noexcept = 0;
    virtual void SetVoiceLooping(VoiceID voice, bool looping) noexcept = 0;
    // By value: twelve bytes in registers, where the facade's const FVec3&
    // would cost an indirection for nothing.
    virtual void SetVoicePosition(VoiceID voice, FVec3 position) noexcept = 0;

    // --- Inline bridge: compiled in the consumer's TU, never on the wire -----

    void PostEvent(const AudioEvent& event) noexcept {
        PostEvent(COM::InChain(event));
    }

    [[nodiscard]] auto CreateVoice(COM::Span<const uint8_t> encodedBytes, const Audio::Voice& desc) noexcept
        -> COM::Result<VoiceID> {
        return CreateVoice(encodedBytes, COM::InChain(desc));
    }

protected:
    ~IAudioDevice() = default;
};

inline auto IAudioPost::Device() const noexcept -> const IAudioDevice& {
    return static_cast<const IAudioDevice&>(*this);
}
inline auto IAudioPost::Device() noexcept -> IAudioDevice& {
    return static_cast<IAudioDevice&>(*this);
}
inline bool IAudioPost::Initialized() const noexcept { return Device().Initialized(); }
inline void IAudioPost::PostEvent(const COM::ChainInNode* chain) noexcept { Device().PostEvent(chain); }
inline void IAudioPost::PostEvent(const AudioEvent& event) noexcept { Device().PostEvent(event); }
inline bool IAudioPost::HasClip(AudioClipID clipId) const noexcept { return Device().HasClip(clipId); }

static_assert(COM::AuditInterfaceABI<IAudioDevice>(), "IAudioDevice violates the COM ABI rules.");

} // namespace ZHLN
