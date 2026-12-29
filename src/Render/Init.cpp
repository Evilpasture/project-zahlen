// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Render/FeatureBank.hpp"
#include "Render/FrameExecution.hpp"
#include "Render/PipelineCompiler.hpp"
#include "Render/PresentationState.hpp"
#include "Render/Renderer.hpp"
#include "Render/ResourceStore.hpp"
#include "Render/SceneBindings.hpp"
#include "Render/SceneHeapLayout.hpp"
#include "Vulkan/Pipeline/ComputePass.hpp"
#include <Core/EngineLog.hpp>
#include <Core/Error.hpp>
#include <ShaderBindings.hpp>
#include <Threading/TaskSystem.hpp>
#include <utility>

namespace ZHLN::Renderer {

std::expected<void, ErrorCode> Device::InitDiagnosticsAndProfiling() {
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
        .and_then([&]() { return transferCmdRing.Init(ctx.Device(), ctx.TransferQueue()); });
}

auto Device::ProvokeDeviceLostInternal(const FeatureBank& features, const PresentationState& presentation) const -> std::expected<void, ErrorCode> {
    if (!features.compute.hangGpu.pipeline.Valid()) {
        return {};
    }

    if (ctx.PhysicalInfo().properties.properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU) {
        Log("Skipping hang-GPU dispatch on CPU Vulkan device '{}'; it would SIGSEGV a worker thread.", ctx.PhysicalInfo().properties.properties.deviceName);
        return {};
    }

    if (const VkCommandBuffer cmd = presentation.FrameCommand(); cmd != VK_NULL_HANDLE) {
        features.compute.hangGpu.Bind(cmd);
        features.compute.hangGpu.DispatchGroups(cmd, 1, 1, 1);
    } else {
        if (auto immediate = Vk::ExecuteImmediate(
                graphicsCmdRing,
                [&](auto immediateCmd) -> auto {
                    features.compute.hangGpu.Bind(immediateCmd);
                    features.compute.hangGpu.DispatchGroups(immediateCmd, 1, 1, 1);
                }
            );
            !immediate) [[unlikely]] {
            return std::unexpected(immediate.error());
        }
    }
    return {};
}

namespace {

std::expected<void, ErrorCode> InitCorePipelines(Device& device, SceneBindings& bindings, FrameExecution& frame, FeatureBank& features) {
    PipelineCompiler pipelineCompiler {device, bindings};
    static_assert(
        SceneBindingsMatchSet<kSceneHeapSet0, Shaders::Modules::BasicVSShadow, Shaders::Modules::ShadowPS, Shaders::Modules::ShadowAtlasVS>(),
        "Shadow vertex/fragment shaders must bind GlobalSceneRegistry at Set 0 (matching sceneHeapMappings)."
    );
    return frame.InitLineBuffers()
        .and_then([&]() { return features.BuildLinePipeline(); })
        .and_then([&]() { return features.BuildEmissivePipeline(); })
        .and_then([&]() { return features.BuildForwardCapturePipelines(); })
        .and_then([&]() { return features.BuildHangGpuPipeline(); })
        .and_then([&]() { return features.BuildHiZPipeline(); })
        .and_then([&]() {
            return features.shadows.CompileCascadePipelines(
                pipelineCompiler, Vk::CreateShaderDesc<Shaders::Modules::BasicVSShadow>(), Vk::CreateShaderDesc<Shaders::Modules::ShadowPS>()
            );
        })
        .and_then([&]() {
            return features.shadows.CompileAtlasPipeline(
                pipelineCompiler, Vk::CreateShaderDesc<Shaders::Modules::ShadowAtlasVS>(), Vk::CreateShaderDesc<Shaders::Modules::ShadowPS>()
            );
        })
        .and_then([&]() { return features.InitCSGPipelines(); });
}

} // namespace

auto InitSubsystems(
    Device&            device,
    SceneBindings&     bindings,
    ResourceStore&     resources,
    PresentationState& presentation,
    FrameExecution&    frame,
    FeatureBank&       features,
    const Config&      cfg,
    int                width,
    int                height
) -> std::expected<void, ErrorCode> {
    device.pipelineBinaries.Init(device.ctx.Device(), device.ctx.PipelineBinariesSupported() && cfg.enablePipelineBinaries, cfg.initialPipelineBinaryData);

    return device.allocator.Init(device.ctx)
        .and_then([&]() {
            device.deletionQueue.Init(device.allocator);
            return device.stagingRingBuffer.Init(
                device.allocator, device.ctx.Device(), device.ctx.GraphicsQueue(), static_cast<VkDeviceSize>(64 * 1024 * 1024)
            );
        })
        .and_then([&]() {
            return device.transferRingBuffer.Init(
                device.allocator, device.ctx.Device(), device.ctx.TransferQueue(), static_cast<VkDeviceSize>(64 * 1024 * 1024)
            );
        })
        .and_then([&]() { return device.InitDiagnosticsAndProfiling(); })
        .and_then([&]() { return features.InitShadowResources(); })
        .and_then([&]() { return bindings.InitBindless(resources, frame, features); })
        .and_then([&]() { return features.InitCullingResources(); })
        .and_then([&]() { return InitCorePipelines(device, bindings, frame, features); })
        .and_then([&]() { return presentation.presenter.Init(device.ctx, device.allocator, width, height, cfg.vsync); })
        .and_then([&]() -> std::expected<void, ErrorCode> {
            auto created = Vk::CommandPools<Vk::kFramesInFlight, Vk::QueueTags::Compute>::Create(device.ctx.Device(), device.ctx.ComputeQueue());
            if (!created) [[unlikely]] {
                return std::unexpected(created.error());
            }
            frame.computePools = std::move(*created);
            return features.InitPostProcessing();
        })
        .and_then([&]() -> std::expected<void, ErrorCode> { return features.SetupUI(); })
        .and_then([&]() { return frame.InitParallelRecorders(); });
}

} // namespace ZHLN::Renderer
