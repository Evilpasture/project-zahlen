// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/COM/LoggerTypes.hpp
//
// Fixed-layout wire logging primitives shared by ILogger and sink configuration
// slices: WireLogSource, WireLogContext, and ConsoleSinkConfig, plus the shared
// Layer-0 LogSeverity enum from Zahlen/Core/LogLevel.hpp. Keeping these here
// lets a COM consumer implement or call ILogger without including
// Zahlen/Log.hpp (std::format, ambient sink).

#include <Zahlen/Core/COM/Types.hpp>
#include <Zahlen/Core/LogLevel.hpp>
#include <cstdint>
#include <source_location>
#include <string_view>
#include <type_traits>

namespace ZHLN {

struct ILogger;

// A format string plus where it was written, captured at the call site. The
// wire twin of ZHLN::LogContext (Zahlen/Log.hpp), declared here so a COM
// consumer never includes Zahlen/Log.hpp just to log one line.
struct WireLogContext {
    std::string_view     fmt {};
    std::source_location loc {};

    template <typename T>
        requires std::is_convertible_v<const T&, std::string_view>
    consteval WireLogContext(const T& s, std::source_location l = std::source_location::current()): fmt(s), loc(l) {
    }

    constexpr WireLogContext(std::string_view s, std::source_location l = std::source_location::current()): fmt(s), loc(l) {
    }
};

// ---- Wire logging primitives ----------------------------------------------
// Fixed-layout counterpart of Zahlen/Log.hpp's ZHLN::LogSource (carrying
// COM::StringView instead of std::string_view so it crosses the DSO boundary
// safely). LogSeverity itself is shared with Layer 0 via Core/LogLevel.hpp.
struct WireLogSource {
    COM::StringView file {};
    COM::StringView function {};
    //: Open channel name ("Vulkan", "DeviceLost", "MyPlugin"). Empty when the
    //: call site named none. A *view*: it points into the recording code's
    //: storage, so anything that outlives that code copies it (see
    //: src/engine/com/ErrorTypes.hpp's ErrorRecord).
    COM::StringView channel {};
    uint32_t        line = 0;
};

static_assert(std::is_standard_layout_v<WireLogSource> && std::is_trivially_copyable_v<WireLogSource>);

struct ConsoleSinkConfig {
    bool enabled   = true;
    bool colorize  = true;
    bool useStdErr = true;
};

// There is deliberately no file-sink config: the engine opens no files, and
// handing a raw FILE* across the DSO boundary would make ownership (who closes
// it) and CRT identity the host's problem. A host that wants a log file
// implements ILogger over its own stream and installs it with AddSink.

static_assert(std::is_standard_layout_v<ConsoleSinkConfig> && std::is_trivially_copyable_v<ConsoleSinkConfig>);

} // namespace ZHLN
