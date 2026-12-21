// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// The engine's own log channels. Each one is named where the thing that emits
// it lives; none of them is known to Core.

#include <Core/EngineLog.hpp>

namespace ZHLN {

// One line per device loss, emitted where the loss is *observed*.
inline constexpr LogChannel kDeviceLostLog {"DeviceLost"};

// One line per frame stage that fails outside the protocol's vocabulary: the
// collapse to FramePipelineError::SubsystemFailure promises the reason is
// somewhere, and this is where the frame halves write it.
inline constexpr LogChannel kFrameFailureLog {"FramePipeline"};

} // namespace ZHLN
