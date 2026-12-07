// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>

namespace ZHLN {

enum class LogLevel : uint8_t { Quiet, Moderate, Verbose };

// Shared by both Layer-0 ambient logging (Zahlen/Log.hpp) and the COM logger
// interface (Zahlen/COM/ILogger.hpp) so COM consumers can name LogSeverity
// without including <Zahlen/Log.hpp> or acquiring <format>/ambient-sink state.
enum class LogSeverity : uint8_t { Debug, Info, Warning, Error, Off };

} // namespace ZHLN
