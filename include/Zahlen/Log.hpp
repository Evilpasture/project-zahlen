// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/Log.hpp
//
// Layer-0 public logging value types and pure formatting helper.
// Ambient logging, fiber tags, sink registration, and InternalPanic are
// engine-internal (src/Core/EngineLog.hpp) and export zero DSO symbols.
// Hosts, extensions, plugins, and tests log through COM::ILogger*.

#include <Zahlen/Config.hpp>
#include <Zahlen/Core/LogLevel.hpp>
#include <Zahlen/Core/Platform.hpp>
#include <Zahlen/Core/ResourceID.hpp>
#include <cstdint>
#include <format>
#include <source_location>
#include <string>
#include <string_view>
#include <type_traits>

namespace ZHLN {

enum class LogTarget : uint8_t { StdErr, StdOut, File };

struct LogSource {
    std::string_view file {};
    std::string_view function {};
    std::string_view channel {};
    uint32_t         line = 0;
};

struct LogContext {
    std::string_view     fmt;
    std::source_location loc;

    template <typename T>
        requires std::is_convertible_v<const T&, std::string_view>
    consteval LogContext(const T& s, std::source_location l = std::source_location::current()): fmt(s), loc(l) {
    }

    constexpr LogContext(std::string_view s, std::source_location l = std::source_location::current()): fmt(s), loc(l) {
    }

    [[nodiscard]] auto Source() const noexcept -> LogSource {
        return LogSource {
            .file     = loc.file_name(),
            .function = loc.function_name(),
            .line     = static_cast<uint32_t>(loc.line()),
        };
    }
};

using LogFilterFn = bool (*)(LogSeverity severity, void* userData) noexcept;
using LogSinkFn   = void (*)(LogSeverity severity, LogSource source, std::string_view message, void* userData) noexcept;
using LogFlushFn  = void (*)(void* userData) noexcept;

struct LogSink {
    LogFilterFn filter   = nullptr;
    LogSinkFn   write    = nullptr;
    LogFlushFn  flush    = nullptr;
    void*       userData = nullptr;
};

static_assert(std::is_trivially_copyable_v<LogSink>, "LogSink is copied as one indivisible value.");
static_assert(sizeof(LogSink) <= 4 * sizeof(void*), "LogSink must stay four words or smaller.");

namespace LogDetail {

constexpr auto SeverityTag(const LogSeverity severity) noexcept -> std::string_view {
    switch (severity) {
        case LogSeverity::Debug:
            return "DEBUG";
        case LogSeverity::Info:
            return "INFO";
        case LogSeverity::Warning:
            return "WARN";
        case LogSeverity::Error:
            return "ERROR";
        case LogSeverity::Off:
            return "OFF";
    }
    return "INFO";
}

constexpr auto SeverityColor(const LogSeverity severity) noexcept -> std::string_view {
    switch (severity) {
        case LogSeverity::Debug:
            return "\x1b[90m";
        case LogSeverity::Info:
            return {};
        case LogSeverity::Warning:
            return "\x1b[33m";
        case LogSeverity::Error:
            return "\x1b[31m";
        case LogSeverity::Off:
            return {};
    }
    return {};
}

constexpr std::string_view kColorReset = "\x1b[0m";

[[nodiscard]] inline auto BaseName(const std::string_view path) noexcept -> std::string_view {
    if (const size_t slash = path.find_last_of("/\\"); slash != std::string_view::npos) {
        return path.substr(slash + 1);
    }
    return path;
}

} // namespace LogDetail

[[nodiscard]] inline auto FormatLogLine(LogSeverity severity, LogSource source, std::string_view message, bool colorize)
    -> std::string {
    const std::string_view file = LogDetail::BaseName(source.file);
    std::string            channelPrefix;
    if (!source.channel.empty()) {
        channelPrefix = std::format("[{}] ", source.channel);
    }
    if (severity == LogSeverity::Info && !colorize) {
        return std::format("[{}:{}] {}{}", file, source.line, channelPrefix, message);
    }
    if (colorize) {
        return std::format(
            "[{}:{}] {}[{}{}{}] {}",
            file,
            source.line,
            channelPrefix,
            LogDetail::SeverityColor(severity),
            LogDetail::SeverityTag(severity),
            LogDetail::kColorReset,
            message
        );
    }
    return std::format("[{}:{}] {}[{}] {}", file, source.line, channelPrefix, LogDetail::SeverityTag(severity), message);
}

} // namespace ZHLN
