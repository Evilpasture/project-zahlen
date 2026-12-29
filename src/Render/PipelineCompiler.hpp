// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Render/Renderer.hpp"
#include "Render/SceneBindings.hpp"
#include "Vulkan/Pipeline/ComputePass.hpp"
#include "Vulkan/Pipeline/FullscreenPass.hpp"
#include "Vulkan/Pipeline/HeapBindings.hpp"
#include <Core/ErrorCode.hpp>
#include <initializer_list>
#include <span>

namespace ZHLN::Renderer {

template <typename PassT>
struct GraphicsPassDesc {
    PassT&                  pass;
    Vk::VertexStageSource   vs;
    Vk::FragmentStageSource ps;
    VkFormat                colorFormat;
    bool                    additive = false;
};

template <typename PassT>
GraphicsPassDesc(PassT&, Vk::VertexStageSource, Vk::FragmentStageSource, VkFormat, bool = false) -> GraphicsPassDesc<PassT>;

/// The device-side state every heap pipeline build reaches for, bundled once
/// at init: the device handle and its context queries, the scene bindings
/// (heap manager, scene mappings, bake bindings), the pipeline binary store
/// and the allocator. The build helpers used to take `(Device&, SceneBindings&)`
/// just to unpack device.ctx.Device(), bindings.heapManager and
/// &device.pipelineBinaries at every call; they are methods here instead. One
/// compiler lives with the subsystems it serves (Session holds it, FeatureBank
/// shares it): the VkDevice handle is resolved per call through Device(), so
/// constructing it beside the Device -- before the handle exists -- is safe.
struct PipelineCompiler {
    Device&                  deviceRef;
    Vk::Context&             ctx;
    SceneBindings&           bindings;
    Vk::HeapManager&         heapManager;
    Vk::PipelineBinaryStore* binaries;
    Vk::Allocator&           allocator;
    Vk::CommandRing<Vk::QueueTags::Graphics, 8>& graphicsCmdRing;

    PipelineCompiler(Device& deviceArg, SceneBindings& bindingsRef) noexcept:
        deviceRef(deviceArg),
        ctx(deviceArg.ctx),
        bindings(bindingsRef),
        heapManager(bindingsRef.heapManager),
        binaries(&deviceArg.pipelineBinaries),
        allocator(deviceArg.allocator),
        graphicsCmdRing(deviceArg.graphicsCmdRing) {
    }

    [[nodiscard]] auto Device() const noexcept -> VkDevice {
        return deviceRef.ctx.Device();
    }

    template <typename LayoutT>
    [[nodiscard]] auto BuildPassHelper(
        Vk::FullscreenPass<LayoutT>&  pass,
        Vk::VertexStageSource         vs,
        Vk::FragmentStageSource       ps,
        std::initializer_list<VkFormat> colorFormats,
        bool                            additive      = false,
        const Vk::HeapMappingTable*     extraMappings = nullptr
    ) noexcept -> std::expected<void, ErrorCode> {
        return LoadAndCreateShaders(vs, ps).and_then([&](auto&& shaders) -> std::expected<void, ErrorCode> {
            return pass.BuildHeap(
                Device(), heapManager, shaders.View(), colorFormats, GPUABI::kScenePushLayout.heapIndexOffset, Vk::HeapLifecycle::Frame, additive,
                binaries, extraMappings
            );
        });
    }

    template <typename LayoutT>
    [[nodiscard]] auto BuildPassVariants(
        Vk::FullscreenPass<LayoutT>&        pass,
        Vk::VertexStageSource               vs,
        Vk::FragmentStageSource             ps,
        std::initializer_list<VkFormat>     colorFormats,
        std::span<const VkSpecializationInfo> specInfos,
        bool                                  additive      = false,
        const Vk::HeapMappingTable*           extraMappings = nullptr
    ) noexcept -> std::expected<void, ErrorCode> {
        return LoadAndCreateShaders(vs, ps).and_then([&](auto&& shaders) -> std::expected<void, ErrorCode> {
            return pass.BuildHeapVariants(
                Device(), heapManager, shaders.View(), colorFormats, specInfos, GPUABI::kScenePushLayout.heapIndexOffset, Vk::HeapLifecycle::Frame,
                additive, binaries, extraMappings
            );
        });
    }

    template <typename PassT>
    [[nodiscard]] auto BuildDescribedPass(const GraphicsPassDesc<PassT>& desc) noexcept -> std::expected<void, ErrorCode> {
        return BuildPassHelper(desc.pass, desc.vs, desc.ps, {desc.colorFormat}, desc.additive);
    }

    // Binds one heap-indexed compute pass: reflect the descriptor set, allocate its
    // heap rows, then build the pipeline against those rows. The reflected layout is
    // a local -- it is consumed entirely inside this call, so nothing keeps a copy of
    // it alive on the frame the way the old per-pass layout fields did.
    template <Vk::ShaderProgram Module, typename PushConstants>
    [[nodiscard]] auto BuildBoundTyped(Vk::BoundComputePass<Vk::TypedComputePass<Module, PushConstants>>& bound) -> std::expected<void, ErrorCode> {
        const auto          shader = Vk::CreateShaderDesc<Module>();
        Vk::ReflectedLayout layout;
        if (!layout.Build(Device(), shader, VK_SHADER_STAGE_COMPUTE_BIT)) {
            return std::unexpected(Vk::PipelineBuilderError::PipelineCreationFailed);
        }
        if (auto built = Vk::BuildHeapPassBindings(heapManager, layout.sets[0], 0, GPUABI::kScenePushLayout.heapIndexOffset, Vk::HeapLifecycle::Frame, bound.bindings);
            !built) {
            return std::unexpected(built.error());
        }
        Vk::HeapMappingArena mappingArena {heapManager};
        return bound.pass.Init(Device(), mappingArena.Map(bound.bindings.mappings), bound.bindings.indexPushOffset, binaries);
    }

    // The runtime-SPIR-V twin of BuildBoundTyped, for passes that are not template
    // instantiations over a shader module.
    [[nodiscard]] auto BuildBoundDynamic(Vk::BoundComputePass<Vk::DynamicComputePass>& bound, std::span<const uint8_t> spirv)
        -> std::expected<void, ErrorCode> {
        const auto          shader = Vk::CreateShaderDesc(spirv);
        Vk::ReflectedLayout layout;
        if (!layout.Build(Device(), shader, VK_SHADER_STAGE_COMPUTE_BIT)) {
            return std::unexpected(Vk::PipelineBuilderError::PipelineCreationFailed);
        }
        if (auto built = Vk::BuildHeapPassBindings(heapManager, layout.sets[0], 0, GPUABI::kScenePushLayout.heapIndexOffset, Vk::HeapLifecycle::Frame, bound.bindings);
            !built) {
            return std::unexpected(built.error());
        }
        Vk::HeapMappingArena mappingArena {heapManager};
        return bound.pass.BuildHeap(Device(), shader, mappingArena.Map(bound.bindings.mappings), bound.bindings.indexPushOffset, binaries);
    }
};

} // namespace ZHLN::Renderer
