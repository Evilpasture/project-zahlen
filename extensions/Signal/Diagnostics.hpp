// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstddef>
#include <span>
#include <string_view>

namespace ZHLN::Diagnostics {

// Signal-free low-level diagnostic hooks owned by extensions/Signal.
// StackTrace.cpp and FaultRegion.cpp are shared with libzahlen_engine.so
// (compiled hidden inside the engine DSO, zero ZHLN_API exports).
void InitializeSymbolResolver() noexcept;
auto CaptureStackTrace(std::span<char> out, int maxFrames = 128) noexcept -> size_t;
void DumpFaultRegion(const void* faultAddress) noexcept;
void WriteDiagnosticError(std::string_view msg) noexcept;
void SaveTerminalState() noexcept;
void EmergencyRestoreTerminal() noexcept;

} // namespace ZHLN::Diagnostics
