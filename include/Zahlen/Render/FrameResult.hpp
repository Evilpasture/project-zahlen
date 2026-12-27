// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Zahlen/Core/Description.hpp>
#include <cstdint>

namespace ZHLN {

// Public frame outcome vocabulary; `ok`, `skipped`, and `FrameResult` cross
// the COM boundary as COM::Result<T, FrameResult>. (The internal
// FrameOutcome<T> alias lives in src/Render/Outcome.hpp.)
struct FrameSkipped {};

struct PresentSuboptimal {};

enum class FrameResult : uint8_t {
    TargetRecreationFailed ZHLN_ANNOTATION(ZHLN::Description<"The renderer could not recreate the swapchain and its targets"> {}) = 1,

    DeviceLost ZHLN_ANNOTATION(ZHLN::Description<"The graphics device was lost (VK_ERROR_DEVICE_LOST)"> {}),
};

static_assert(static_cast<uint32_t>(FrameResult::TargetRecreationFailed) != 0,
              "0 means 'no error' in every COM wire field; no FrameResult may use it.");

}
