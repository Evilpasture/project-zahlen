// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/COM/IProfiler.hpp
//
// Read-only CPU/GPU profiling metrics borrowed through IEngine::Borrow<IProfiler>().
// Recording stays engine-internal (src/Core/Profiler.hpp) with zero ZHLN_API exports.

#include <Zahlen/Core/COM/Contract.hpp>
#include <Zahlen/Core/COM/IObject.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <Zahlen/Core/COM/Types.hpp>

#include <cstdint>

namespace ZHLN {

struct IProfiler : COM::IObject {
    // history holds the metric's most recent samples, oldest first.
    // sampleCount is the lifetime total of samples taken by the metric.
    using MetricCallback = void (*)(
        COM::StringView        name,
        float                  cpuTimeMS,
        float                  rollingAverageMS,
        COM::Span<const float> history,
        uint64_t               sampleCount,
        void*                  userData
    ) noexcept;

    virtual void IterateMetrics(MetricCallback callback, void* userData) const noexcept = 0;

  protected:
    ~IProfiler() = default;
};

static_assert(COM::AuditInterfaceABI<IProfiler>(), "IProfiler violates the COM ABI rules.");

namespace COM {

template <>
struct InterfaceContract<ZHLN::IProfiler> {
    [[nodiscard]] static consteval auto Hash() noexcept -> uint64_t {
        return CombinedContractHash<ZHLN::IProfiler>();
    }
};

} // namespace COM

} // namespace ZHLN
