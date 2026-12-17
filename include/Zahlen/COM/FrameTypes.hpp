// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <Zahlen/Core/Description.hpp>
#include <cstdint>
namespace ZHLN {
enum class FramePipelineError : uint8_t {
    FrameInProgress  ZHLN_ANNOTATION(ZHLN::Description<"A frame is already advancing or waiting for completion."> {}) = 1,
    NoPendingFrame   ZHLN_ANNOTATION(ZHLN::Description<"No advanced frame is waiting for completion."> {})            = 2,
    InvalidDeltaTime ZHLN_ANNOTATION(ZHLN::Description<"Frame delta must be finite and nonnegative."> {})             = 3,
    // The renderer's own frame stage failed for a reason that is not part of
    // this vocabulary; the reason was written to the log.
    SubsystemFailure ZHLN_ANNOTATION(ZHLN::Description<"A frame stage failed inside the engine; the reason is in the log."> {}) = 4,
    DeviceLost       ZHLN_ANNOTATION(ZHLN::Description<"The graphics device was lost and the engine is closing."> {})            = 5,
};
} // namespace ZHLN
