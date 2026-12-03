// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/COM/LoggerTypes.hpp
//
// Fixed-layout logging primitives shared by ILogger, sink configuration
// slices, and (via an alias in Zahlen/Log.hpp) the Panic/Assert traps:
// LogSeverity, LogSource, LogContext and ConsoleSinkConfig. ILogger names the
// first two, so they are declared here -- public, installed, and unambiguously
// COM's -- rather than in an engine-private header where the same names also
// exist for Layer 0.

#include <Zahlen/Core/COM/Types.hpp>
#include <cstdint>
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

// ---- Wire logging primitives ----------------------------------------------
// Declared here, in the public COM surface, and deliberately NOT aliases of
// Zahlen/Log.hpp's ZHLN::LogSeverity / ZHLN::LogSource: a COM consumer must not
// acquire Layer 0 (source_location, std::format, the ambient sink) by including
// a logger header. The values match the Layer-0 enums one for one;
// src/engine/com/LoggerHub.cpp asserts that.
//
// They live *here* because ILogger names them: an interface whose parameters
// are declared in a header the SDK does not install cannot be implemented by
// anyone outside the tree, and one whose parameter names resolve differently
// depending on include order is not one interface at all.
enum class LogSeverity : uint8_t { Debug, Info, Warning, Error, Off };

struct LogSource {
    StringView file {};
    StringView function {};
    //: Open channel name ("Vulkan", "DeviceLost", "MyPlugin"). Empty when the
    //: call site named none. A *view*: it points into the recording code's
    //: storage, so anything that outlives that code copies it (see
    //: src/engine/com/ErrorTypes.hpp's ErrorRecord).
    StringView channel {};
    uint32_t   line = 0;
};

static_assert(std::is_standard_layout_v<LogSource> && std::is_trivially_copyable_v<LogSource>);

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
