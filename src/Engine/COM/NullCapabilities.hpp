// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Zahlen/COM/IActionReader.hpp>
#include <Zahlen/COM/IAudioPost.hpp>
#include <Zahlen/Core/COM/Ref.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>

namespace ZHLN::COM {

// The read capabilities a host that has no input device and no audio device
// hands its scheduled systems.
//
// A logic world is a headless simulation runtime: there is no window, so no
// input is ever actuated, and no audio device, so nothing is ever played. Those
// are answers, not absences -- a system that asks for an action gets "not
// actuated", which is exactly what the real facade answers for an action no map
// defines, and a system that posts an audio event has posted it into a device
// that is not initialized, which is already documented as a no-op.
//
// Handing out null pointers instead would make every system test every borrowed
// pointer for null on every frame, and a system that forgot would dereference
// null. These objects exist so that RunContext::actions and RunContext::audio
// are never null in a world that is running systems.

class NullActionReader final : public Implements<NullActionReader, IActionReader> {
  public:
    // These are single objects with static storage duration, so the inherited
    // refcount must never reach zero: Implements::Release deletes the object
    // when it does, and deleting a static object is undefined behaviour. They
    // are handed out borrowed and are never owned, so there is nothing to
    // count, and both calls report one reference for ever -- the same shape as
    // the empty array view in ArrayView.hpp.
    uint32_t AddRef() noexcept override { return 1; }
    uint32_t Release() noexcept override { return 1; }

    [[nodiscard]] bool HasActionMap(StringView) const noexcept override { return false; }
    [[nodiscard]] bool IsActionMapEnabled(StringView) const noexcept override { return false; }
    [[nodiscard]] InputRoutingConfig GetRouting() const noexcept override { return InputRoutingConfig {}; }

    // A zeroed state is what the real facade returns for an action no enabled
    // map defines, so a system reading input in a headless world sees the same
    // "simply not actuated" answer it would see with a keyboard untouched.
    [[nodiscard]] ActionState Action(ActionID) const noexcept override { return ActionState {}; }
    [[nodiscard]] ActionState ActionForSeat(ActionID, PlayerSeat) const noexcept override { return ActionState {}; }
    [[nodiscard]] InputDeviceKind LastActiveDevice() const noexcept override { return InputDeviceKind::KeyboardMouse; }
    [[nodiscard]] BindingCaptureStatus CaptureStatus() const noexcept override { return BindingCaptureStatus::Idle; }
};

class NullAudioPost final : public Implements<NullAudioPost, IAudioPost> {
  public:
    // Static storage duration, so never deleted; see NullActionReader above.
    uint32_t AddRef() noexcept override { return 1; }
    uint32_t Release() noexcept override { return 1; }

    // False is the documented answer for "no audio device, headless run, or a
    // world that has no audio at all", and every other call below is documented
    // as a no-op in that state.
    [[nodiscard]] bool Initialized() const noexcept override { return false; }
    void PostEvent(const ChainInNode*) noexcept override {}
    [[nodiscard]] bool HasClip(AudioClipID) const noexcept override { return false; }
};

// One process-wide instance of each. They are stateless, they hold no
// reference count, and they are never destroyed, so one object serves every
// world in the process.
[[nodiscard]] IActionReader* BorrowNullActionReader() noexcept;
[[nodiscard]] IAudioPost* BorrowNullAudioPost() noexcept;

} // namespace ZHLN::COM
