// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "render/RenderInternal.hpp"
#include "vulkan/VulkanHeader.hpp"
#include "vulkan/pipeline/FullscreenPass.hpp"
#include <core/ErrorCode.hpp>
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

template <typename LayoutT>
[[nodiscard]] inline auto BuildPassHelper(
    RenderContext::Impl*            self,
    Vk::FullscreenPass<LayoutT>&    pass,
    Vk::VertexStageSource           vs,
    Vk::FragmentStageSource         ps,
    std::initializer_list<VkFormat> colorFormats,
    bool                            additive      = false,
    const Vk::HeapMappingTable*     extraMappings = nullptr
) noexcept -> std::expected<void, ErrorCode> {
    return self->LoadAndCreateShaders(vs, ps).and_then([&](auto&& shaders) -> std::expected<void, ErrorCode> {
        return pass.BuildHeap(
            self->ctx.Device(), self->heapManager, shaders.View(), colorFormats, GpuAbi::kScenePushLayout.heapIndexOffset, Vk::HeapLifecycle::Frame, additive,
            &self->pipelineBinaries, extraMappings
        );
    });
}

template <typename LayoutT>
[[nodiscard]] inline auto BuildPassVariants(
    RenderContext::Impl*                  self,
    Vk::FullscreenPass<LayoutT>&          pass,
    Vk::VertexStageSource                 vs,
    Vk::FragmentStageSource               ps,
    std::initializer_list<VkFormat>       colorFormats,
    std::span<const VkSpecializationInfo> specInfos,
    bool                                  additive      = false,
    const Vk::HeapMappingTable*           extraMappings = nullptr
) noexcept -> std::expected<void, ErrorCode> {
    return self->LoadAndCreateShaders(vs, ps).and_then([&](auto&& shaders) -> std::expected<void, ErrorCode> {
        return pass.BuildHeapVariants(
            self->ctx.Device(), self->heapManager, shaders.View(), colorFormats, specInfos, GpuAbi::kScenePushLayout.heapIndexOffset, Vk::HeapLifecycle::Frame,
            additive, &self->pipelineBinaries, extraMappings
        );
    });
}

template <typename PassT>
[[nodiscard]] inline auto BuildDescribedPass(RenderContext::Impl* self, const GraphicsPassDesc<PassT>& desc) noexcept -> std::expected<void, ErrorCode> {
    return BuildPassHelper(self, desc.pass, desc.vs, desc.ps, {desc.colorFormat}, desc.additive);
}

} // namespace ZHLN::Renderer
