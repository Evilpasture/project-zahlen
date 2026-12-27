// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/COM/ILogger.hpp
//
// Logging is dependency-injected: a logger is a standalone refcounted COM
// object created via COM::CreateLogger *before* COM::CreateEngine and
// handed directly to it as a nullable ILogger* parameter, so startup failures
// log into the caller's sink and a failed CreateEngine never strands the
// log. ILogger is the minimal sink interface (trivial to mock in tests);
// ILoggerHub is the C# ILoggerFactory analogue that owns sinks and the minimum
// severity. The interface is six calls over fixed-layout values and includes
// no Layer-0 ambient sink header. The helpers below format -- one
// std::vformat per *enabled* line, and the severity gate runs first, so a line
// that is off costs a branch and nothing else. They exist so a COM consumer
// can write a line without acquiring Layer-0's ambient sink.
//
// There is no per-call category: WireLogSource captures file/function/line via
// std::source_location, and the channel names the subsystem.
// Nothing here is a global: whoever creates an engine decides where its
// lines go.

#include <Zahlen/COM/LoggerTypes.hpp>
#include <format>
#include <source_location>
#include <string>
#include <string_view>
#include <utility>
#include <Zahlen/Common.h>
#include <Zahlen/Config.hpp>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Core/COM/Contract.hpp>
#include <Zahlen/Core/COM/IObject.hpp>
#include <Zahlen/Core/COM/Ref.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <Zahlen/Core/COM/Types.hpp>
#include <Zahlen/Core/LogLevel.hpp>
#include <cstdint>
#include <expected>

namespace ZHLN {

// Explicit tag keeps channel names distinct from format strings.
struct WireLogChannel {
    std::string_view name {};
    explicit constexpr WireLogChannel(std::string_view n = {}) noexcept : name(n) {}
};

struct ILogger : COM::IObject {
    [[nodiscard]] virtual bool IsEnabled(LogSeverity severity) const noexcept                                    = 0;
    virtual void               Write(LogSeverity severity, WireLogSource source, COM::StringView message) const noexcept = 0;
    virtual void               Flush() const noexcept                                                            = 0;

    template <typename... Args>
    static void Debug(const ILogger* logger, WireLogContext ctx, Args&&... args) noexcept;

    template <typename... Args>
    static void Debug(const ILogger* logger, WireLogChannel channel, WireLogContext ctx, Args&&... args) noexcept;

    template <typename... Args>
    static void Info(const ILogger* logger, WireLogContext ctx, Args&&... args) noexcept;

    template <typename... Args>
    static void Info(const ILogger* logger, WireLogChannel channel, WireLogContext ctx, Args&&... args) noexcept;

    template <typename... Args>
    static void Warn(const ILogger* logger, WireLogContext ctx, Args&&... args) noexcept;

    template <typename... Args>
    static void Warn(const ILogger* logger, WireLogChannel channel, WireLogContext ctx, Args&&... args) noexcept;

    template <typename... Args>
    static void Error(const ILogger* logger, WireLogContext ctx, Args&&... args) noexcept;

    template <typename... Args>
    static void Error(const ILogger* logger, WireLogChannel channel, WireLogContext ctx, Args&&... args) noexcept;

  protected:
    ~ILogger() = default;
};

struct ILoggerHub : ILogger {
    virtual void SetMinSeverity(LogSeverity minSeverity) noexcept          = 0;
    // Takes a second reference on `sink`; RemoveSink drops it.
    virtual auto AddSink(ILogger* sink) noexcept -> COM::Result<uint64_t>  = 0;
    virtual void RemoveSink(uint64_t token) noexcept                       = 0;

  protected:
    ~ILoggerHub() = default;
};

static_assert(COM::AuditInterfaceABI<ILogger>(), "ILogger violates the COM ABI rules.");
static_assert(COM::AuditInterfaceABI<ILoggerHub>(), "ILoggerHub violates the COM ABI rules.");

// ---- Consumer-TU logging (never in the vtable) -----------------------------
// Formats one line and hands it over using shared LogSeverity, a channel name,
// and COM::StringView, without including Zahlen/Log.hpp or acquiring the
// ambient sink. Overloads cleanly alongside Zahlen/Log.hpp's Log(LogContext, ...)
// and Log(LogChannel, LogContext, ...).
template <LogSeverity S = LogSeverity::Info, typename... Args>
inline void LogTo(const ILogger* logger, const std::string_view channel, const WireLogContext ctx, Args&&... args) noexcept {
    if constexpr (S == LogSeverity::Debug && !isDev) {
        return;
    } else {
        if (logger == nullptr || !logger->IsEnabled(S)) {
            return;
        }
        const std::string   message = std::vformat(ctx.fmt, std::make_format_args(args...));
        const WireLogSource source {
            .file     = COM::StringView(ctx.loc.file_name()),
            .function = COM::StringView(ctx.loc.function_name()),
            .channel  = COM::StringView(channel),
            .line     = static_cast<uint32_t>(ctx.loc.line()),
        };
        logger->Write(S, source, COM::StringView(message.data(), message.size()));
    }
}

template <typename... Args>
inline void ILogger::Debug(const ILogger* logger, WireLogContext ctx, Args&&... args) noexcept {
    LogTo<LogSeverity::Debug>(logger, {}, ctx, std::forward<Args>(args)...);
}

template <typename... Args>
inline void ILogger::Debug(const ILogger* logger, WireLogChannel channel, WireLogContext ctx, Args&&... args) noexcept {
    LogTo<LogSeverity::Debug>(logger, channel.name, ctx, std::forward<Args>(args)...);
}

template <typename... Args>
inline void ILogger::Info(const ILogger* logger, WireLogContext ctx, Args&&... args) noexcept {
    LogTo<LogSeverity::Info>(logger, {}, ctx, std::forward<Args>(args)...);
}

template <typename... Args>
inline void ILogger::Info(const ILogger* logger, WireLogChannel channel, WireLogContext ctx, Args&&... args) noexcept {
    LogTo<LogSeverity::Info>(logger, channel.name, ctx, std::forward<Args>(args)...);
}

template <typename... Args>
inline void ILogger::Warn(const ILogger* logger, WireLogContext ctx, Args&&... args) noexcept {
    LogTo<LogSeverity::Warning>(logger, {}, ctx, std::forward<Args>(args)...);
}

template <typename... Args>
inline void ILogger::Warn(const ILogger* logger, WireLogChannel channel, WireLogContext ctx, Args&&... args) noexcept {
    LogTo<LogSeverity::Warning>(logger, channel.name, ctx, std::forward<Args>(args)...);
}

template <typename... Args>
inline void ILogger::Error(const ILogger* logger, WireLogContext ctx, Args&&... args) noexcept {
    LogTo<LogSeverity::Error>(logger, {}, ctx, std::forward<Args>(args)...);
}

template <typename... Args>
inline void ILogger::Error(const ILogger* logger, WireLogChannel channel, WireLogContext ctx, Args&&... args) noexcept {
    LogTo<LogSeverity::Error>(logger, channel.name, ctx, std::forward<Args>(args)...);
}

// Untagged: Log(logger, "loaded {} parts", n) -- LogTo with no channel, so the
// line renders without a [Channel] prefix.
template <LogSeverity S = LogSeverity::Info, typename... Args>
inline void Log(const ILogger* logger, const WireLogContext ctx, Args&&... args) noexcept {
    LogTo<S>(logger, {}, ctx, std::forward<Args>(args)...);
}

namespace COM {

// Exported by libzahlen_engine (kept in ZHLN::COM for stable DSO symbol exports).
// Accepts ConsoleSinkConfig chain nodes in `sinks`; when `sinks` is nullptr the
// hub gets one console sink. A file sink is the host's: implement ILogger over
// its own stream and AddSink it, so the engine never opens or closes a file.
// The returned hub has one reference, already taken -- adopt it, do not AddRef it.
// Named explicitly, as ZHLN::COM::CreateLogger(...). The owning std::expected
// spelling that most callers want is ZHLN::CreateLogger, declared below.
ZHLN_API auto CreateLogger(
    LogLevel           level,
    const ChainInNode* sinks
) noexcept -> COM::Result<ILoggerHub*>;

static_assert(AuditFunctionABI<&CreateLogger>(), "CreateLogger violates the COM ABI rules.");
} // namespace COM

// A function object for the same reason as ZHLN::CreateEngine: ordinary
// unqualified lookup finding a variable suppresses argument-dependent lookup, so
// CreateLogger(level, COM::InChain(sink)) keeps resolving here instead of
// colliding with the exported ZHLN::COM::CreateLogger, which differs from it
// only in return type.
struct CreateLoggerOwned {
    [[nodiscard]] auto operator()(
        LogLevel                level = LogLevel::Moderate,
        const COM::ChainInNode* sinks = nullptr
    ) const noexcept -> std::expected<COM::Ref<ILoggerHub>, COM::Error> {
        const COM::Result<ILoggerHub*> created = COM::CreateLogger(level, sinks);
        if (!created.HasValue()) return std::unexpected(created.Error());
        // The hub came out of the shared library, so its static type is a
        // claim until its own QueryInterface confirms it.
        COM::Ref<ILoggerHub> hub = COM::VerifyAndAdopt(created.Value());
        if (!hub) return std::unexpected(COM::Error::LayoutMismatch);
        return hub;
    }

    template <COM::ChainPayload... SinkTs>
        requires (sizeof...(SinkTs) > 0)
    [[nodiscard]] auto operator()(LogLevel level, const SinkTs&... sinks) const noexcept
        -> std::expected<COM::Ref<ILoggerHub>, COM::Error> {
        return (*this)(level, COM::InChain(sinks...));
    }
};
inline constexpr CreateLoggerOwned CreateLogger {};

} // namespace ZHLN
