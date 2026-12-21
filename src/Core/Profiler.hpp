// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Engine-private CPU profiler. External callers read metrics exclusively via
// IEngine::Borrow<IProfiler>() (<Zahlen/COM/IProfiler.hpp>).

#include <cstddef>
#include <cstdint>
#include <source_location>
#include <string_view>
#include <utility>

namespace ZHLN {

class CPUProfiler {
  public:
    static void Record(std::string_view name, float timeMS) noexcept;

    using MetricCallback = void (*)(
        const char* name, float cpuTimeMS, float rollingAverageMS, const float* history, size_t historyCount, uint64_t sampleCount, void* userData
    );
    static void IterateMetrics(MetricCallback callback, void* userData) noexcept;
};

struct ScopedTimer {
    const char* name;
    uint64_t    start;

    explicit ScopedTimer(const char* n = nullptr, std::source_location loc = std::source_location::current()) noexcept;

    ~ScopedTimer() noexcept;
};

template <typename Func>
decltype(auto) ProfileScope(const char* name, Func&& func, std::source_location loc = std::source_location::current()) {
    ScopedTimer timer(name, loc);
    return std::forward<Func>(func)();
}

} // namespace ZHLN
