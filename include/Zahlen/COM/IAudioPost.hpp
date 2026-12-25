// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Read/post audio capability shared by scheduled systems and IAudioDevice.

#include <Zahlen/Audio/Values.hpp>
#include <Zahlen/COM/Types.hpp>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Core/COM/IObject.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>

namespace ZHLN {

// What a scheduled system needs from audio: ask whether it is live, ask whether
// a clip is cached, and post an event. These are its own virtuals, so any object
// that answers them is a valid IAudioPost, and the engine's audio device is the
// one that answers in a running engine. A host without an audio subsystem, such
// as a headless ILogicWorld, lends no IAudioPost at all, and a system that takes
// AudioPost is refused when it is registered there. This interface used to
// forward by casting *this to IAudioDevice, which is undefined behaviour for
// every IAudioPost that was not really an IAudioDevice. That cast is gone.
struct IAudioPost : COM::IObject {
    // False when the audio device behind this interface did not initialize.
    // Every other call below stays safe to make and becomes a no-op while it is
    // false.
    [[nodiscard]] virtual bool Initialized() const noexcept = 0;

    // Queued, not played here: the mixer drains events on its own thread.
    // Supported node: AudioEvent. No-op when uninitialized or headless.
    virtual void PostEvent(const COM::ChainInNode* eventChain) noexcept = 0;

    [[nodiscard]] virtual bool HasClip(AudioClipID clipId) const noexcept = 0;

    // --- Inline bridge: compiled in the consumer's TU, never on the wire -----

    void PostEvent(const AudioEvent& event) noexcept {
        PostEvent(COM::InChain(event));
    }

  protected:
    ~IAudioPost() = default;
};

static_assert(COM::AuditInterfaceABI<IAudioPost>(), "IAudioPost violates the COM ABI rules.");

} // namespace ZHLN
