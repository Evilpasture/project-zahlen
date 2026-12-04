// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Zahlen/Core/Description.hpp>
#include <cstdint>

namespace ZHLN {

// FrameOutcome<T> used to live here as std::expected<std::optional<T>,
// ErrorCode>. It is an engine-internal alias now (src/render/RenderOutcome.hpp):
// what a caller outside src/ sees is the enum below, which is the whole of the
// vocabulary a frame reports. `ok`, `skipped` and `failed-with-a-FrameResult`
// cross the COM boundary as COM::Result<T, FrameResult>.
struct FrameSkipped {};

struct PresentSuboptimal {};

enum class FrameResult : uint8_t {
    TargetRecreationFailed ZHLN_ANNOTATION(ZHLN::Description<"The renderer could not recreate the swapchain and its targets"> {}) = 1,

    DeviceLost ZHLN_ANNOTATION(ZHLN::Description<"The graphics device was lost (VK_ERROR_DEVICE_LOST)"> {}),
};

static_assert(static_cast<uint32_t>(FrameResult::TargetRecreationFailed) != 0,
              "0 means 'no error' in every COM wire field; no FrameResult may use it.");

}
