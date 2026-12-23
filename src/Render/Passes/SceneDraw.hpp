// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Vulkan/Header.hpp"

#include "Render/Constants.hpp"
#include "Render/Frame.hpp"
#include "Render/Passes/SceneDrawResources.hpp"
#include <ShaderBindings.hpp>
#include <Zahlen/Core/Array.hpp>
#include <Zahlen/Render/Meshlet.hpp>
#include <cstdint>

namespace ZHLN::Renderer::Passes {

enum class RenderPassType : uint8_t { Main, Shadow };

[[nodiscard]] constexpr auto IsForwardTransparent(uint32_t instanceFlags) noexcept -> bool {
    constexpr uint32_t kAlphaBlend   = 2u;
    constexpr uint32_t kTransmission = 1u << 10;
    constexpr uint32_t kAdditive     = 1u << 21;

    return (instanceFlags & 0xFFu) == kAlphaBlend || (instanceFlags & (kTransmission | kAdditive)) != 0u;
}

[[nodiscard]] constexpr auto IsForwardOnly(uint32_t instanceFlags) noexcept -> bool {
    constexpr uint32_t kUnlit      = 1u << 11;
    constexpr uint32_t kClearcoat  = 1u << 14;
    constexpr uint32_t kAnisotropy = 1u << 15;
    constexpr uint32_t kSheen      = 1u << 16;
    constexpr uint32_t kSpecular   = 1u << 18;

    return IsForwardTransparent(instanceFlags) || (instanceFlags & (kUnlit | kClearcoat | kAnisotropy | kSheen | kSpecular)) != 0u;
}

[[nodiscard]] constexpr auto HasDeferredEmission(uint32_t instanceFlags) noexcept -> bool {
    constexpr uint32_t kEmissive = 1u << 17;
    return (instanceFlags & kEmissive) != 0u && !IsForwardOnly(instanceFlags);
}

[[nodiscard]] auto IsVisibleIn(DrawFlags flags, RenderPassType passType) noexcept -> bool;

[[nodiscard]] auto UseMeshPath(const DrawCommand& drawCmd, VkPipeline pipelineOverride, bool meshShadingActive) noexcept -> bool;

[[nodiscard]] constexpr auto TaskGroupCount(uint32_t meshletCount) noexcept -> uint32_t {
    return (meshletCount + kMeshletsPerTaskGroup - 1) / kMeshletsPerTaskGroup;
}

template <typename T>
void SubmitDrawInstanced(
    Vk::CommandEncoder& encoder,
    const DrawCommand&  drawCmd,
    const uint32_t      instanceIdx,
    const T&            pushConstants,
    const bool          meshShadingActive,
    VkPipeline          pipelineOverride = VK_NULL_HANDLE
) noexcept {
    const auto* nativeMat   = drawCmd.material;
    const auto  doubleSided = (drawCmd.instanceData.flags & (1U << 9U)) != 0;
    encoder.SetCullMode(doubleSided ? VK_CULL_MODE_NONE : VK_CULL_MODE_BACK_BIT);

    if (UseMeshPath(drawCmd, pipelineOverride, meshShadingActive)) {
        encoder.DrawMeshTasks<Shaders::Modules::BasicTask>(
            {.pipeline = nativeMat->meshPipeline, .groupCountX = TaskGroupCount(drawCmd.instanceData.meshletCount), .groupCountY = 1, .groupCountZ = 1},
            pushConstants
        );
        return;
    }

    // An override is the pass's own pipeline, not a reason to skip the draw:
    // BackgroundGBuffer hands over the material's pipeline, DrawCSGMeshes
    // hands over the stencil/difference/intersection pipelines, and
    // TranslucentPre hands over the prepass pipeline. Only a draw that has
    // neither an override nor a material pipeline is undrawable. This branch
    // used to be an if/else over the *material* test, so every caller that
    // supplied an override returned here and submitted nothing -- which is why
    // the 3D skybox never rasterized.
    auto* pipeline = pipelineOverride;
    if (pipeline == VK_NULL_HANDLE) {
        if (nativeMat == nullptr || nativeMat->pipeline == VK_NULL_HANDLE) {
            return;
        }
        pipeline = nativeMat->pipeline;
    }

    const auto vertexCount = drawCmd.instanceData.iboAddress != 0 ? drawCmd.instanceData.indexCount : drawCmd.instanceData.vertexCount;

    encoder.DrawInstanced<Shaders::Modules::BasicVS, Shaders::Modules::BasicVSForward>(
        {.pipeline = pipeline, .vertexCount = vertexCount, .instanceCount = 1, .firstVertex = 0, .firstInstance = instanceIdx}, pushConstants
    );
}

void DrawCSGMeshes(Frame& ctx, Vk::CommandEncoder& encoder, const CsgResources& csg, VkExtent3D extent) noexcept;

void Draw3DParticles(Frame& ctx, Vk::CommandEncoder& encoder, const MeshParticlePipelines& particles) noexcept;

void Draw3DParticleShadows(Frame& ctx, Vk::CommandEncoder& encoder, const MeshParticlePipelines& particles) noexcept;

using GBufferTargets = SceneDrawResources<VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL>;

[[nodiscard]] auto GBufferSceneTargets(Frame& frame) noexcept -> GBufferTargets;

[[nodiscard]] auto BuildGroupRanges(const Frame& frame) -> ZHLN::Array<GroupRange>;

} // namespace ZHLN::Renderer::Passes
