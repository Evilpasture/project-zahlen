// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/COM/LoggerTypes.hpp
//
// Fixed-layout logging primitives shared by ILogger, sink configuration
// slices, and (via an alias in Zahlen/Log.hpp) the Panic/Assert traps.

#include <Zahlen/COM/ErrorTypes.hpp>
#include <Zahlen/Core/COM/Types.hpp>
#include <source_location>
#include <string_view>
#include <type_traits>

namespace ZHLN::COM {

struct ILogger;


// A format string plus where it was written, captured at the call site. The
// COM twin of ZHLN::LogContext, declared here rather than aliased so a COM
// consumer never includes Zahlen/Log.hpp to log one line.
struct LogContext {
    std::string_view     fmt {};
    std::source_location loc {};

    template <typename T>
        requires std::is_convertible_v<const T&, std::string_view>
    consteval LogContext(const T& s, std::source_location l = std::source_location::current()): fmt(s), loc(l) {
    }

    constexpr LogContext(std::string_view s, std::source_location l = std::source_location::current()): fmt(s), loc(l) {
    }
};

struct ConsoleSinkConfig {
    bool enabled   = true;
    bool colorize  = true;
    bool useStdErr = true;
};

// There is deliberately no file-sink config: the engine opens no files, and
// handing a raw FILE* across the DSO boundary would make ownership (who closes
// it) and CRT identity the host's problem. A host that wants a log file
// implements COM::ILogger over its own stream and installs it with AddSink.

static_assert(std::is_standard_layout_v<ConsoleSinkConfig> && std::is_trivially_copyable_v<ConsoleSinkConfig>);

} // namespace ZHLN::COM
