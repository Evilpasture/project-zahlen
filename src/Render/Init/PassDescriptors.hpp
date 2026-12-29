// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Render/Renderer.hpp"
#include "Render/SceneBindings.hpp"
#include "Vulkan/Header.hpp"
#include "Vulkan/Pipeline/FullscreenPass.hpp"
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

template <typename LayoutT>
[[nodiscard]] inline auto BuildPassHelper(
    Device&                       device,
    SceneBindings&                bindings,
    Vk::FullscreenPass<LayoutT>&  pass,
    Vk::VertexStageSource         vs,
    Vk::FragmentStageSource       ps,
    std::initializer_list<VkFormat> colorFormats,
    bool                            additive      = false,
    const Vk::HeapMappingTable*     extraMappings = nullptr
) noexcept -> std::expected<void, ErrorCode> {
    return LoadAndCreateShaders(vs, ps).and_then([&](auto&& shaders) -> std::expected<void, ErrorCode> {
        return pass.BuildHeap(
            device.ctx.Device(), bindings.heapManager, shaders.View(), colorFormats, GPUABI::kScenePushLayout.heapIndexOffset, Vk::HeapLifecycle::Frame, additive,
            &device.pipelineBinaries, extraMappings
        );
    });
}

template <typename LayoutT>
[[nodiscard]] inline auto BuildPassVariants(
    Device&                             device,
    SceneBindings&                      bindings,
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
            device.ctx.Device(), bindings.heapManager, shaders.View(), colorFormats, specInfos, GPUABI::kScenePushLayout.heapIndexOffset, Vk::HeapLifecycle::Frame,
            additive, &device.pipelineBinaries, extraMappings
        );
    });
}

template <typename PassT>
[[nodiscard]] inline auto BuildDescribedPass(Device& device, SceneBindings& bindings, const GraphicsPassDesc<PassT>& desc) noexcept
    -> std::expected<void, ErrorCode> {
    return BuildPassHelper(device, bindings, desc.pass, desc.vs, desc.ps, {desc.colorFormat}, desc.additive);
}

} // namespace ZHLN::Renderer
