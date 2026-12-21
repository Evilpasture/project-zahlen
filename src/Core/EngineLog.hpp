// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Core/EngineLog.hpp (engine-private)
//
// The ambient logging sink, fiber-tagged formatter, channels, Panic/Assert,
// and GetCurrentFiberID -- all kept strictly inside libzahlen_engine.so with
// zero ZHLN_API exports. External callers log through COM::ILogger* instead.

#include <Zahlen/Log.hpp>
#include <cstdint>
#include <cstdio>
#include <format>
#include <functional>
#include <ranges>
#include <source_location>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace ZHLN {

extern void ASSERTION_FAILED_AT_COMPILE_TIME();

// Current fiber identifier written into engine-formatted log lines (defined in
// src/Threading/Thread.cpp). Never exported from libzahlen_engine.so.
[[nodiscard]] auto GetCurrentFiberID() -> uint64_t;

void SetLogSink(LogSink sink) noexcept;

inline void SetLogSink(const LogSinkFn write, void* const userData) noexcept {
    SetLogSink(LogSink {.filter = nullptr, .write = write, .flush = nullptr, .userData = userData});
}

[[nodiscard]] auto GetLogSink() noexcept -> LogSink;

void SetLogLevel(LogSeverity minimum) noexcept;

[[nodiscard]] auto AmbientLogEnabled(LogSeverity severity) noexcept -> bool;
void               WriteAmbientLog(LogSeverity severity, LogSource source, std::string_view message) noexcept;

namespace LogDetail {

template <LogSeverity S, typename... Args>
inline void EmitAmbient(const std::string_view channelName, const LogContext ctx, Args&&... args) noexcept {
    if constexpr (S == LogSeverity::Debug && !isDev) {
        return;
    }
    const LogSink sink = GetLogSink();
    if (sink.write != nullptr && sink.filter != nullptr) {
        if (!sink.filter(S, sink.userData)) {
            return;
        }
    } else if (!AmbientLogEnabled(S)) {
        return;
    }
    LogSource source = ctx.Source();
    source.channel   = channelName;
    const std::string message = std::vformat(ctx.fmt, std::make_format_args(args...));
    if (sink.write != nullptr) {
        sink.write(S, source, message, sink.userData);
        return;
    }
    WriteAmbientLog(S, source, message);
}

} // namespace LogDetail

[[nodiscard]] inline auto FormatEngineLogLine(LogSeverity severity, LogSource source, std::string_view message, bool colorize)
    -> std::string {
    const uint64_t fiberId = GetCurrentFiberID();
    char           fiberTag[24];
    if (fiberId == 0) {
        std::snprintf(fiberTag, sizeof(fiberTag), "Thread");
    } else if (fiberId == 1) {
        std::snprintf(fiberTag, sizeof(fiberTag), "Main");
    } else {
        std::snprintf(fiberTag, sizeof(fiberTag), "%#llx", static_cast<unsigned long long>(fiberId));
    }
    const std::string_view file = LogDetail::BaseName(source.file);
    std::string            channelPrefix;
    if (!source.channel.empty()) {
        channelPrefix = std::format("[{}] ", source.channel);
    }
    if (severity == LogSeverity::Info && !colorize) {
        return std::format("[{}:{}] [Fiber:{}] {}{}", file, source.line, fiberTag, channelPrefix, message);
    }
    if (colorize) {
        return std::format(
            "[{}:{}] [Fiber:{}] {}[{}{}{}] {}",
            file,
            source.line,
            fiberTag,
            channelPrefix,
            LogDetail::SeverityColor(severity),
            LogDetail::SeverityTag(severity),
            LogDetail::kColorReset,
            message
        );
    }
    return std::format("[{}:{}] [Fiber:{}] {}[{}] {}", file, source.line, fiberTag, channelPrefix, LogDetail::SeverityTag(severity), message);
}

struct LogChannel {
    std::string_view name {};

    template <typename... Args>
    void Debug(const LogContext ctx, Args&&... args) const noexcept {
        LogDetail::EmitAmbient<LogSeverity::Debug>(name, ctx, std::forward<Args>(args)...);
    }
    template <typename... Args>
    void Info(const LogContext ctx, Args&&... args) const noexcept {
        LogDetail::EmitAmbient<LogSeverity::Info>(name, ctx, std::forward<Args>(args)...);
    }
    template <typename... Args>
    void Warn(const LogContext ctx, Args&&... args) const noexcept {
        LogDetail::EmitAmbient<LogSeverity::Warning>(name, ctx, std::forward<Args>(args)...);
    }
    template <typename... Args>
    void Error(const LogContext ctx, Args&&... args) const noexcept {
        LogDetail::EmitAmbient<LogSeverity::Error>(name, ctx, std::forward<Args>(args)...);
    }
};

inline constexpr LogChannel kLog {};

template <LogSeverity S = LogSeverity::Info, typename... Args>
inline void Log(const LogContext ctx, Args&&... args) noexcept {
    LogDetail::EmitAmbient<S>(std::string_view {}, ctx, std::forward<Args>(args)...);
}

template <LogSeverity S = LogSeverity::Info, typename... Args>
inline void Log(const LogChannel channel, const LogContext ctx, Args&&... args) noexcept {
    LogDetail::EmitAmbient<S>(channel.name, ctx, std::forward<Args>(args)...);
}

[[noreturn]] void InternalPanic(const char* file, uint32_t line, std::string_view message);

template <typename... Args>
[[noreturn]] void Panic(LogContext ctx, Args&&... args) {
    std::string formatted = std::vformat(ctx.fmt, std::make_format_args(args...));
    InternalPanic(ctx.loc.file_name(), ctx.loc.line(), formatted);
}

template <typename... Args>
void PanicIf(bool condition, LogContext ctx, Args&&... args) {
    if (condition) {
        Panic(ctx, std::forward<Args>(args)...);
    }
}

template <typename... Args>
inline void Assert(bool condition, LogContext ctx, Args&&... args) {
    if consteval {
        if (!condition) {
            ASSERTION_FAILED_AT_COMPILE_TIME();
        }
    }

    if (!condition) {
        if constexpr (isDev) {
            std::string formatted = std::vformat(ctx.fmt, std::make_format_args(args...));
            InternalPanic(ctx.loc.file_name(), ctx.loc.line(), formatted);
        } else {
            [[assume(false)]];
        }
    }
}

inline void Assert(bool condition, std::source_location loc = std::source_location::current()) {
    if consteval {
        if (!condition) {
            ASSERTION_FAILED_AT_COMPILE_TIME();
        }
    }

    if (!condition) {
        if constexpr (isDev) {
            InternalPanic(loc.file_name(), loc.line(), "Assertion failed.");
        } else {
            [[assume(false)]];
        }
    }
}

template <std::ranges::contiguous_range A, std::ranges::contiguous_range B, typename... Args>
    requires std::ranges::sized_range<A> && std::ranges::sized_range<B>
void AssertNoAliasing(const A& src, const B& dst, LogContext ctx, const Args&... args) {
    const bool overlap = [](std::span<const std::byte> a, std::span<const std::byte> b) {
        const std::less<> less {};
        return a.empty() || b.empty() ? false : less(a.data(), b.data() + b.size()) && less(b.data(), a.data() + a.size());
    }(std::as_bytes(std::span {std::ranges::data(src), std::ranges::size(src)}), std::as_bytes(std::span {std::ranges::data(dst), std::ranges::size(dst)}));

    if constexpr (isDev) {
        if (overlap) [[unlikely]] {
            const std::string formatted = std::vformat(ctx.fmt, std::make_format_args(args...));
            InternalPanic(ctx.loc.file_name(), ctx.loc.line(), formatted);
        }
    } else {
        [[assume(!overlap)]];
    }
}

} // namespace ZHLN
