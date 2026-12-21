// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Core/EngineLog.hpp>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace ZHLN::Diagnostics {

// Shared implementations compiled into both libzahlen_engine.so (hidden) and
// zahlen_signal (static) from src/Engine/Diagnostics/{StackTrace,FaultRegion}.cpp.
void InitializeSymbolResolver() noexcept;
auto CaptureStackTrace(std::span<char> out, int maxFrames = 128) noexcept -> size_t;
void DumpFaultRegion(const void* faultAddress) noexcept;

void WriteToChannel(LogTarget channel, std::string_view msg) noexcept;

inline void WriteErr(std::string_view msg) noexcept {
    WriteToChannel(LogTarget::StdErr, msg);
}

void WriteDiagnosticError(std::string_view msg) noexcept;
void EmergencyRestoreTerminal() noexcept;

auto SafeRead(std::span<const std::byte> src, std::span<std::byte> dest) noexcept -> bool;

} // namespace ZHLN::Diagnostics

namespace ZHLN {

// Engine-internal raw backtrace formatter used by GPU fault dumps.
[[nodiscard]] auto GetPoorMansStacktrace() -> std::string;

} // namespace ZHLN
