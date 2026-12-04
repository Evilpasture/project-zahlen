// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>

namespace ZHLN {

// How much the engine validates at runtime. The ordinals are mirrored by
// Vk::ValidationMode so the renderer's translation stays a static_cast; keep
// them in step if this ever grows.
enum class ValidationMode : uint8_t { Off = 0, On = 1, GPU = 2 };

} // namespace ZHLN
