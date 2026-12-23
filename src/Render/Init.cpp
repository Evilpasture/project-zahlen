// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Render/Internal.hpp"
#include "Render/SceneHeapLayout.hpp"
#include "Vulkan/Pipeline/ComputePass.hpp"
#include <ShaderBindings.hpp>
#include <Core/Error.hpp>
#include <Core/EngineLog.hpp>
#include <Threading/TaskSystem.hpp>
#include <utility>

namespace ZHLN::Renderer {

auto Context::Impl::LoadAndCreateShaders(Vk::VertexStageSource vs, Vk::FragmentStageSource ps) const noexcept
    -> std::expected<Vk::OwnedShaderStages, ErrorCode> {
    auto vertex   = LoadShaderData(vs);
    auto fragment = LoadShaderData(ps);

    return Vk::OwnedShaderStages::Create(std::move(vertex), std::move(fragment), vs.entryPoint, ps.entryPoint);
}

std::expected<void, ErrorCode> Context::Impl::InitDiagnosticsAndProfiling() {
    if (!ctx.RayTracingSupported()) {
        kLog.Warn("Ray tracing not enabled on this device. RTR will be disabled.");
    } else {
        Log("Ray tracing enabled (acceleration structure + ray query).");
    }

    const bool meshShaderQueries = ctx.HasFeature<VkPhysicalDeviceMeshShaderFeaturesEXT>([](const VkPhysicalDeviceMeshShaderFeaturesEXT& f) -> bool {
        return f.meshShaderQueries == VK_TRUE;
    });
    if (auto res = diagnostics.gpuProfiler.Init(ctx.Device(), ctx.Physical(), ctx.PhysicalInfo().graphicsFamily, meshShaderQueries); !res) {
        return std::unexpected(res.error());
    }
    if (!diagnostics.gpuProfiler.Enabled()) {
        kLog.Warn("GPU timestamps unavailable on this device/queue family; frame profiling is disabled.");
    }

    return graphicsCmdRing.Init(ctx.Device(), ctx.GraphicsQueue())
        .and_then([&]() { return transferCmdRing.Init(ctx.Device(), ctx.TransferQueue()); })
        .and_then([&]() { return computeCmdRing.Init(ctx.Device(), ctx.ComputeQueue()); });
}

std::expected<void, ErrorCode> Context::Impl::InitCorePipelines() {
    static_assert(
        SceneBindingsMatchSet<kSceneHeapSet0, Shaders::Modules::BasicVSShadow, Shaders::Modules::ShadowPS, Shaders::Modules::ShadowAtlasVS>(),
        "Shadow vertex/fragment shaders must bind GlobalSceneRegistry at Set 0 (matching sceneHeapMappings)."
    );
    return InitLineBuffers()
        .and_then([&]() { return BuildLinePipeline(); })
        .and_then([&]() { return BuildEmissivePipeline(); })
        .and_then([&]() { return BuildForwardCapturePipelines(); })
        .and_then([&]() { return BuildHangGpuPipeline(); })
        .and_then([&]() { return BuildHiZPipeline(); })
        .and_then([&]() {
            return shadows.CompileCascadePipelines(
                *this, ctx.Device(), Vk::CreateShaderDesc<Shaders::Modules::BasicVSShadow>(), Vk::CreateShaderDesc<Shaders::Modules::ShadowPS>()
            );
        })
        .and_then([&]() {
            return shadows.CompileAtlasPipeline(
                *this, ctx.Device(), Vk::CreateShaderDesc<Shaders::Modules::ShadowAtlasVS>(), Vk::CreateShaderDesc<Shaders::Modules::ShadowPS>()
            );
        })
        .and_then([&]() { return InitCSGPipelines(); });
}

std::expected<void, ErrorCode> Context::Impl::InitParallelRecorders() {
    uint32_t workerCount = TaskSystem::GetWorkerCount() + 1;
    if (workerCount == 0) {
        workerCount = 1;
    }
    workerCmds.resize(workerCount);

    for (auto& worker: workerCmds) {
        for (auto& pool: worker.pools) {
            auto created = Vk::CommandPool<Vk::QueueTags::Graphics>::Create(ctx.Device(), ctx.GraphicsQueue());
            if (!created) [[unlikely]] {
                return std::unexpected(created.error());
            }
            pool = std::move(*created);
            if (auto res = pool.AllocateSecondary(256); !res) [[unlikely]] {
                return std::unexpected(res.error());
            }
        }
    }

    for (auto& recorder: parallelRecorders) {
        if (auto initialized = recorder.Init(ctx.Device(), ctx.GraphicsQueue()); !initialized) {
            return std::unexpected(initialized.error());
        }
    }
    return {};
}

std::expected<void, ErrorCode> Context::Impl::InitSubsystems(const Config& cfg, int width, int height) {
    pipelineBinaries.Init(ctx.Device(), ctx.PipelineBinariesSupported() && cfg.enablePipelineBinaries, cfg.initialPipelineBinaryData);

    return allocator.Init(ctx)
        .and_then([&]() {
            deletionQueue.Init(allocator);
            return stagingRingBuffer.Init(
                allocator, ctx.Device(), ctx.GraphicsQueue(), static_cast<VkDeviceSize>(64 * 1024 * 1024)
            );
        })
        .and_then([&]() {
            return transferRingBuffer.Init(
                allocator, ctx.Device(), ctx.TransferQueue(), static_cast<VkDeviceSize>(64 * 1024 * 1024)
            );
        })
        .and_then([&]() { return InitDiagnosticsAndProfiling(); })
        .and_then([&]() { return InitShadowResources(); })
        .and_then([&]() { return InitBindless(); })
        .and_then([&]() { return InitCullingResources(); })
        .and_then([&]() { return InitCorePipelines(); })
        .and_then([&]() { return presenter.Init(ctx, allocator, width, height, cfg.vsync); })
        .and_then([&]() -> std::expected<void, ErrorCode> {
            auto created = Vk::CommandPools<Vk::kFramesInFlight, Vk::QueueTags::Compute>::Create(ctx.Device(), ctx.ComputeQueue());
            if (!created) [[unlikely]] {
                return std::unexpected(created.error());
            }
            computePools = std::move(*created);
            return InitPostProcessing();
        })
        .and_then([&]() -> std::expected<void, ErrorCode> { return SetupUI(); })
        .and_then([&]() { return InitParallelRecorders(); });
}

} // namespace ZHLN::Renderer
