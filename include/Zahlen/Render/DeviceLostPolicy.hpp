// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>

namespace ZHLN {

// How the engine responds when the graphics device is lost at runtime.
//
//   Recover   -- Recreate the renderer and restore virtualized resources from
//                CPU-side backups under the same logical IDs.
//   Terminate -- Skip CPU-side backups to save memory. On device loss, flush
//                any vendor fault dump, log once, transition the engine into
//                an inert closing state, and report DeviceLost at the frame
//                boundary instead of recreating the device.
enum class DeviceLostPolicy : uint8_t {
    Recover   = 0,
    Terminate = 1,
};

} // namespace ZHLN
