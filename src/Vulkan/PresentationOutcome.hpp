// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Core/ErrorCode.hpp>
#include <cstdint>
#include <expected>
#include <optional>

namespace ZHLN::Vk {

template <typename T>
using PresentationOutcome = std::expected<std::optional<T>, ErrorCode>;

struct PresentSuboptimal {};

// Device loss has no shared code here: each of the six domains spells the
// member itself. Aggregation lives in Render/DeviceLoss.hpp (IsDeviceLost).

} // namespace ZHLN::Vk
