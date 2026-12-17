// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "EngineCOM.hpp"

#include <engine/EngineLog.hpp>
#include <render/RenderContext.hpp>

namespace ZHLN::COM {

Result<void, FramePipelineError> EngineCOM::AdvanceFrame(float dt) noexcept {
    const auto result = m_engine->AdvanceFrame(dt);
    if (!result)
        return FrameFailure(result.error());
    return Success;
}

Result<void, FramePipelineError> EngineCOM::FinishFrame() noexcept {
    const auto result = m_engine->FinishFrame();
    if (!result)
        return FrameFailure(result.error());
    return Success;
}

void EngineCOM::CancelFrame() noexcept {
    (void)m_engine->CancelFrame();
}

bool EngineCOM::FramePending() const noexcept {
    return m_engine->FramePending();
}

// The engine's frame halves raise FramePipelineError into an engine-private
// ErrorCode; the interface answers in that same vocabulary, so the code is
// read back rather than collapsed into a subsystem failure. What is left is
// a stage that failed for a reason the protocol does not name -- so the
// reason is written to the log before the code is collapsed.
auto EngineCOM::FrameFailure(const ErrorCode code) noexcept -> FramePipelineError {
    if (code == FrameResult::DeviceLost) {
        return FramePipelineError::DeviceLost;
    }
    if (const auto known = code.get<FramePipelineError>()) {
        return *known;
    }
    ZHLN::Log<ZHLN::LogSeverity::Error>(kFrameFailureLog, "frame stage failed: {}", code);
    return FramePipelineError::SubsystemFailure;
}

Option<float> EngineCOM::PacedDeltaTime() const noexcept {
    const auto value = Device().GetPacedDeltaTime();
    return value ? Option<float>(*value) : Option<float> {};
}

} // namespace ZHLN::COM
