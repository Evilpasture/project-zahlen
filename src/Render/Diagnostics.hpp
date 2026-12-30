// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Render/Constants.hpp"
#include "Vulkan/Rendering.hpp"
#include "Vulkan/Diagnostics/GPU.hpp"
#include <Zahlen/Render/PipelineStats.hpp>
#include <atomic>
#include <cstdint>

namespace ZHLN::Renderer {

struct Diagnostics {
    explicit Diagnostics(Vk::Context& device) noexcept: ctx(device) {
    }

    Vk::Context& ctx;

    FrameProfiler      gpuProfiler;
    Vk::GPUDiagnostics gpuDiagnostics;

    GpuPipelineCounters pendingPipelineCounters {};

    std::atomic<uint32_t> invalidDrawWarningCount {0};

    void ResetUnwrittenTargetWarning() noexcept {
        warnedUnwrittenTarget = false;
    }

    // True exactly once per stretch in which no target was written: the
    // first caller warns, later ones stay quiet until a UI draw resets.
    [[nodiscard]] auto ConsumeUnwrittenTargetWarning() noexcept -> bool {
        const bool warn          = !warnedUnwrittenTarget;
        warnedUnwrittenTarget = true;
        return warn;
    }

  private:
    bool warnedUnwrittenTarget = false;
};

} // namespace ZHLN::Renderer
