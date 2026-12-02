// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/COM/IAudioDevice.hpp
//
// Audio playback as the public API sees it. Voices are addressed by ID and the
// mixing context stays inside the library; AudioEvent and VoiceDesc cross via
// reflected ChainInNode headers so descriptor evolution is layout-checked.

#include <Zahlen/Audio/AudioValues.hpp>
#include <Zahlen/COM/Types.hpp>
#include <Zahlen/Asset/AssetID.hpp>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Core/COM/IObject.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <Zahlen/Math/Vec3.hpp>

#include <type_traits>

namespace ZHLN::COM {

static_assert(std::is_standard_layout_v<AudioEvent> && std::is_trivially_copyable_v<AudioEvent>);
static_assert(std::is_standard_layout_v<VoiceDesc> && std::is_trivially_copyable_v<VoiceDesc>);

struct IAudioDevice : IObject {
    // False on a machine with no audio device, or in a headless run. Every
    // other call below stays safe to make; they become no-ops.
    [[nodiscard]] virtual bool Initialized() const noexcept = 0;

    // Queued, not played here: the mixer drains events on its own thread.
    // Supported node: AudioEvent. No-op when uninitialized or headless.
    virtual void PostEvent(const ChainInNode* eventChain) noexcept = 0;

    // Supported node: VoiceDesc (nullptr uses default VoiceDesc). Returns
    // VoiceID {} inside the Result when the encoded bytes are empty or
    // every voice slot is taken; returns an Error on chain validation failure.
    virtual Result<VoiceID> CreateVoice(Span<const uint8_t> encodedBytes, const ChainInNode* voiceChain) noexcept = 0;

    // Clip cache, addressed by ID and never by path. A loader reads the bytes
    // (pak, network, literal), caches them once under an AssetID, and everything
    // downstream -- AudioEvent, Components::AudioSourceComponent,
    // CreateVoice(AssetID) -- names only that ID.
    //
    // A Decompressed clip is decoded once, inside CacheClipRaw, into PCM the
    // mixer binds straight to a sound; a Streamed clip keeps its encoded bytes
    // and each voice decodes them itself. HasClip() is what a loader should ask
    // before reading the file at all, and it is per device, not process-global.
    virtual void CacheClipRaw(AssetID assetId, Span<const std::byte> encodedBytes, AudioPlaybackMode mode) noexcept = 0;
    virtual void ReleaseClipRaw(AssetID assetId) noexcept                                               = 0;
    virtual void ClearClips() noexcept                                                                  = 0;
    [[nodiscard]] virtual bool HasClip(AssetID assetId) const noexcept                                  = 0;

    virtual void               PlayVoice(VoiceID voice) noexcept = 0;
    virtual void               StopVoice(VoiceID voice, float fadeOutSeconds) noexcept = 0;
    [[nodiscard]] virtual bool IsVoiceValid(VoiceID voice) const noexcept = 0;

    virtual void SetVoiceVolume(VoiceID voice, float volume) noexcept = 0;
    virtual void SetVoiceLooping(VoiceID voice, bool looping) noexcept = 0;
    // By value: twelve bytes in registers, where the facade's const FVec3&
    // would cost an indirection for nothing.
    virtual void SetVoicePosition(VoiceID voice, FVec3 position) noexcept = 0;

    // --- Ergonomics: compiled in the consumer's TU, never in the library ---

    void PostEvent(const AudioEvent& event) noexcept {
        PostEvent(InChain(event));
    }

    // Short SFX are the common case, so they are the default: decode once now,
    // play many times without touching the codec again.
    void CacheClip(AssetID assetId, Span<const std::byte> encodedBytes, AudioPlaybackMode mode = AudioPlaybackMode::Decompressed) noexcept {
        CacheClipRaw(assetId, encodedBytes, mode);
    }

    [[nodiscard]] auto TryCreateVoice(Span<const uint8_t> encodedBytes, const VoiceDesc& desc) noexcept
        -> Result<VoiceID> {
        return CreateVoice(encodedBytes, InChain(desc));
    }

    auto CreateVoice(Span<const uint8_t> encodedBytes, const VoiceDesc& desc) noexcept -> VoiceID {
        return TryCreateVoice(encodedBytes, desc).ValueOr(VoiceID {});
    }

    auto CreateVoice(Span<const uint8_t> encodedBytes, bool spatialized, bool looping = false,
                     float volume = 1.0F, float pitch = 1.0F) noexcept -> VoiceID {
        VoiceDesc desc {};
        desc.spatialized = spatialized;
        desc.looping     = looping;
        desc.volume      = volume;
        desc.pitch       = pitch;
        return CreateVoice(encodedBytes, desc);
    }

protected:
    ~IAudioDevice() = default;
};

static_assert(AuditInterfaceABI<IAudioDevice>(), "IAudioDevice violates the COM ABI rules.");

} // namespace ZHLN::COM
