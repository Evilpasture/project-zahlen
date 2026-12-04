// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "render/RenderConstants.hpp"
#include "vulkan/Rendering.hpp"
#include "vulkan/diagnostics/GPUDiagnostics.hpp"
#include <Zahlen/Render/PipelineStats.hpp>
#include <atomic>
#include <cstdint>

namespace ZHLN::Renderer {

struct RenderDiagnostics {
    explicit RenderDiagnostics(Vk::Context& device) noexcept: ctx(device) {
    }

    Vk::Context& ctx;

    FrameProfiler      gpuProfiler;
    Vk::GPUDiagnostics gpuDiagnostics;

    GpuPipelineCounters pendingPipelineCounters {};

    std::atomic<uint32_t> invalidDrawWarningCount {0};
    bool                  warnedUnwrittenTarget = false;
};

} // namespace ZHLN::Renderer
