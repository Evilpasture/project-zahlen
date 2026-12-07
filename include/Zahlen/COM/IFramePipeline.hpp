// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <Zahlen/COM/Types.hpp>
#include <Zahlen/COM/FrameTypes.hpp>
#include <Zahlen/Core/COM/IObject.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>

namespace ZHLN {
// Optional queryable capability; IEngine's existing vtable stays unchanged.
// One synchronous host thread owns the frame. No callbacks are registered.
struct IFramePipeline: COM::IObject {
    // Runs input evaluation, fixed physics, simulation/interpolation, transform
    // propagation, command playback and cleanup. Stops before camera projection.
    // dt must be finite and nonnegative. A second advance or Tick is refused
    // until this frame is finished/cancelled; no clock time is consumed on
    // refusal. Both halves answer in this pipeline's own vocabulary -- the
    // refusals above are states a host switches on, not a subsystem failure.
    virtual COM::Result<void, FramePipelineError> AdvanceFrame(float dt) noexcept = 0;
    // Projects the host's final camera poses, culls, renders and commits history.
    // Exactly once per successful advance; CurrentFrame advances on completion.
    virtual COM::Result<void, FramePipelineError> FinishFrame() noexcept = 0;
    // No render, input re-evaluation or physics replay. Preserves presentation
    // history and counts the consumed simulation frame when a frame is pending;
    // idempotent no-op otherwise. Not a simulation rollback.
    virtual void               CancelFrame() noexcept        = 0;
    [[nodiscard]] virtual bool FramePending() const noexcept = 0;

  protected:
    ~IFramePipeline() = default;
};

static_assert(COM::AuditInterfaceABI<IFramePipeline>(), "IFramePipeline violates the COM ABI rules.");

} // namespace ZHLN
