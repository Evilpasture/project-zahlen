// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <CommandLine/CommandLine.hpp>
#include <Zahlen/Config.hpp>
#include <Zahlen/Engine/Clock.hpp>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <string_view>

namespace ZHLN {

struct IEngine;

// Host lifetime shared by the Engine application and Kernel-only applications.
// Construct before the host, destroy after it: the host must release any
// resources used by task workers before its task scope is torn down.
class ProcessScope {
  public:
    ProcessScope();
    ~ProcessScope();

    ProcessScope(const ProcessScope&)                    = delete;
    auto operator=(const ProcessScope&) -> ProcessScope& = delete;
    ProcessScope(ProcessScope&&)                         = delete;
    auto operator=(ProcessScope&&) -> ProcessScope&      = delete;

    static void PollCrashes(IEngine* engine = nullptr);

  private:
    struct Impl;
    std::unique_ptr<Impl> _impl;
};

// Shared host-level frame pacing. Engine::Run is a lower-level Core API and
// retains its own loop; application hosts use this non-GPU pacer instead of
// duplicating sleep/spin policy. A display-paced frame already meets the cap.
class FramePacer {
  public:
    explicit FramePacer(uint32_t maxFramesPerSecond = 0) noexcept;

    [[nodiscard]] static auto BeginFrame() noexcept -> Clock::TimePoint {
        return Clock::SteadyClock::now();
    }
    [[nodiscard]] auto TargetFrameTime() const noexcept -> double {
        return _targetFrameTime;
    }
    [[nodiscard]] auto DisplayPaced(std::optional<float> pacedDt) const noexcept -> bool;
    [[nodiscard]] auto SelectDelta(float wallDt, std::optional<float> pacedDt) const noexcept -> float;
    void               EndFrame(Clock::TimePoint frameStart, std::optional<float> pacedDt) const noexcept;

  private:
    double _targetFrameTime = 0.0;
};

// Returns true when this host process is running in an interactive graphical
// session that should display a modal fatal-error dialog after teardown.
// Honors headless mode, offscreen-only presentation, ZHLN_NO_ERROR_DIALOG,
// and DISPLAY / WAYLAND_DISPLAY on Unix.
[[nodiscard]] auto CanShowFatalErrorDialog(bool headless, bool offscreenOnly) noexcept -> bool;

// Displays a native OS modal error dialog after the host has closed its window
// and engine. No-op when dialogs are unavailable or suppressed; callers must
// still report the failure on stderr before invoking this function.
void ShowFatalErrorDialog(std::string_view title, std::string_view message) noexcept;

struct EngineCliResult {
    bool     helpRequested    = false;
    bool     versionRequested = false;
    bool     graphRequested   = false;
    uint32_t fpsLimit         = 0;
};

// Host-side `EngineConfig` binding for apps, Kernel tools, and bespoke samples.
// Adds host frame-rate pacing (`--fps-limit`), process commands (`--print-graph`,
// `--debug-attach`), and environment defaults (`ZHLN_VALIDATION`, `ZHLN_HEADLESS`)
// on top of `CLI::Parser` so `EngineConfig` and `zahlen_command_line` stay free
// of host loop policy.
[[nodiscard]] auto ParseEngineConfig(
    std::span<char* const> args, EngineConfig& config, std::span<const CLI::Flag> extraFlags = {},
    CLI::ParseConfig parseConfig = {}
) -> std::expected<EngineCliResult, CLI::Failure>;

} // namespace ZHLN
