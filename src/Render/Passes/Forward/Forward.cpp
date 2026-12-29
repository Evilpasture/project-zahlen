// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Render/Passes/Forward/Forward.hpp"
#include "Render/Passes/Forward/Resources.hpp"
#include "Render/Passes/SceneDraw.hpp"
#include "Render/Renderer.hpp"
#include <GeneratedGpuTypes.hpp>
#include <ShaderBindings.hpp>
#include <cstddef>

namespace ZHLN::Renderer::Passes {

namespace {

using ParticleRenderPushConstants = Slang::ParticleRenderPushConstants;
static_assert(GPUABI::ScenePassPayload<ParticleRenderPushConstants>, "a pass payload that outgrew the push blob's prefix, asserted where it is declared");

using LinePushConstants = Slang::LinePushConstants;

[[nodiscard]] auto CanRunForwardOIT(const ForwardResources& forward, const Frame& frame) noexcept -> bool {
    return forward.oitSupported && forward.transCapture.Valid() && forward.transResolve.Valid() && forward.transMaxNodes > 0 &&
           forward.transHeadBuffer.Valid() && forward.transNodeBuffer.Valid() && forward.transCounterBuffer.Valid() &&
           frame.uniforms.transHeadAddress != 0ull && frame.uniforms.transNodeAddress != 0ull;
}

} // namespace

void ForwardOpaque::operator()(Vk::RasterPassContextBase& pass) const noexcept {
    pass.StateViewport(frame.viewport);

    auto&              ctx = frame;
    Vk::CommandEncoder encoder(pass.Cmd());
    for (size_t i = 0; i < ctx.execution.queues.Draws().size(); ++i) {
        const auto& drawCmd = ctx.execution.queues.Draws()[i];
        if (!IsForwardOnly(drawCmd.instanceData.flags) || IsForwardTransparent(drawCmd.instanceData.flags) ||
            drawCmd.material == nullptr || drawCmd.material->pipeline == VK_NULL_HANDLE) {
            continue;
        }
        const ObjectConstants push = {.instanceId = static_cast<uint32_t>(i), .isShadowPass = 0};
        SubmitDrawInstanced(encoder, drawCmd, static_cast<uint32_t>(i), push, ctx.meshShading);
    }
}

void ForwardOITClear::operator()(VkCommandBuffer cmd) const noexcept {
    if (!CanRunForwardOIT(forward, frame)) {
        return;
    }

    Vk::FillBuffer(cmd, forward.transHeadBuffer, 0, 0xFFFFFFFFu);
    Vk::FillBuffer(cmd, forward.transCounterBuffer, 0, 0u);

    const VkMemoryBarrier2 barrier {
        .sType         = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
        .pNext         = nullptr,
        .srcStageMask  = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
        .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
        .dstStageMask  = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
        .dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT,
    };
    const VkDependencyInfo depInfo {
        .sType              = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .pNext              = nullptr,
        .memoryBarrierCount = 1,
        .pMemoryBarriers    = &barrier,
    };
    vkCmdPipelineBarrier2(cmd, &depInfo);
}

void ForwardTransparentCapture::operator()(Vk::RasterPassContextBase& pass) const noexcept {
    if (!CanRunForwardOIT(forward, frame)) {
        return;
    }

    pass.StateViewport(frame.viewport);

    auto&              ctx = frame;
    Vk::CommandEncoder encoder(pass.Cmd());
    for (size_t i = 0; i < ctx.execution.queues.Draws().size(); ++i) {
        const auto& drawCmd = ctx.execution.queues.Draws()[i];
        if (!IsForwardTransparent(drawCmd.instanceData.flags) || drawCmd.material == nullptr || drawCmd.material->pipeline == VK_NULL_HANDLE) {
            continue;
        }

        const ObjectConstants push = {.instanceId = static_cast<uint32_t>(i), .isShadowPass = 0};
        const bool doubleSided     = (drawCmd.instanceData.flags & (1U << 9U)) != 0;
        encoder.SetCullMode(doubleSided ? VK_CULL_MODE_NONE : VK_CULL_MODE_BACK_BIT);

        if (ctx.meshShading && forward.transCaptureMesh.Valid() && drawCmd.instanceData.meshletCount > 0 &&
            drawCmd.material->meshPipeline != VK_NULL_HANDLE) {
            encoder.DrawMeshTasks<Shaders::Modules::BasicTask>(
                {.pipeline = forward.transCaptureMesh.Get(), .groupCountX = TaskGroupCount(drawCmd.instanceData.meshletCount), .groupCountY = 1, .groupCountZ = 1},
                push
            );
            continue;
        }

        const auto vertexCount = drawCmd.instanceData.iboAddress != 0 ? drawCmd.instanceData.indexCount : drawCmd.instanceData.vertexCount;
        encoder.DrawInstanced<Shaders::Modules::BasicVSForward>(
            {.pipeline = forward.transCapture.Get(), .vertexCount = vertexCount, .instanceCount = 1, .firstVertex = 0, .firstInstance = static_cast<uint32_t>(i)},
            push
        );
    }
}

void ForwardResolve::operator()(VkCommandBuffer cmd) const noexcept {
    if (!CanRunForwardOIT(forward, frame)) {
        return;
    }

    // Ensure fragment-stage atomic linked-list head swaps and node writes are
    // fully visible to the compute resolve dispatch.
    const VkMemoryBarrier2 barrier {
        .sType         = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
        .pNext         = nullptr,
        .srcStageMask  = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
        .srcAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT,
        .dstStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
        .dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT,
    };
    const VkDependencyInfo depInfo {
        .sType              = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .pNext              = nullptr,
        .memoryBarrierCount = 1,
        .pMemoryBarriers    = &barrier,
    };
    vkCmdPipelineBarrier2(cmd, &depInfo);

    const VkExtent2D ext = frame.graphResources.hdrSceneColor.extent;
    if (ext.width == 0 || ext.height == 0) {
        return;
    }

    const bool rtAvailable = frame.device.ctx.RayTracingSupported() && frame.tlasAddresses != nullptr;
    const bool enableRT    = rtAvailable && frame.settings.rayTracing.enableReflections && frame.settings.environment.fullBright == 0;
    const bool rcgiLive    = rtAvailable && frame.settings.rayTracing.enableDiffuseGI && frame.settings.post.giIntensity > 0.0f &&
                          frame.settings.environment.fullBright == 0;

    const ForwardResolvePushConstants push {
        .width           = ext.width,
        .height          = ext.height,
        .maxNodes        = forward.transMaxNodes,
        .enableRT        = enableRT ? 1u : 0u,
        .maxBounces      = 4u,
        .roughnessCutoff = 0.40f,
        .giIntensity     = rcgiLive ? frame.settings.post.giIntensity : 0.0f,
        .flags           = rcgiLive ? 1u : 0u,
    };

    const auto depth    = Vk::Assume<Vk::ComputeRead<Res_Depth>>(frame.ActiveDepthTarget());
    const auto transLit = Vk::Assume<Vk::ComputeRead<Res_TransLighting>>(frame.graphResources.transLightingTarget);
    const auto atlas    = Vk::Assume<Vk::ComputeRead<Res_ShadowAtlas>>(frame.graphResources.shadowAtlas);
    const auto outHdr   = Vk::ImageWrite {frame.graphResources.hdrSceneColor.image.View(VK_IMAGE_ASPECT_COLOR_BIT, 0, 1), VK_IMAGE_LAYOUT_GENERAL};
    const Vk::AsAddressWrite tlas {.address = frame.tlasAddresses != nullptr ? frame.tlasAddresses.Get() : 0};
    const auto probes   = Vk::Assume<Vk::ComputeRead<Res_RcgiProbes>>(frame.graphResources.rcgiProbes);
    const auto cascade0 = Vk::Assume<Vk::ComputeRead<Res_RcgiCascadeA>>(frame.graphResources.rcgiCascadeA);

    const auto block = frame.bindings.heapManager.WriteHeapParameters<Shaders::ForwardResolve>(
        forward.transResolve.bindings,
        Vk::Slot<"texDepth">(depth),
        Vk::Slot<"texTransLighting">(transLit),
        Vk::Slot<"outHdrColor">(outHdr),
        Vk::Slot<"shadowAtlas">(atlas),
        Vk::Slot<"shadowTiles">(frame.shadowTileBuffers),
        Vk::Slot<"tlas">(tlas),
        Vk::Slot<"texRcgiProbes">(probes),
        Vk::Slot<"texRcgiCascade0">(cascade0)
    );

    if (frame.device.ctx.RayTracingSupported()) {
        forward.transResolve.pass.DispatchHeapIndexedThreads<Shaders::Modules::ForwardResolveCS>(
            cmd, block, ext.width, ext.height, 1u, push
        );
    } else {
        forward.transResolve.pass.DispatchHeapIndexedThreads<Shaders::Modules::ForwardResolveNortCS>(
            cmd, block, ext.width, ext.height, 1u, push
        );
    }
}

void Forward::operator()(Vk::RasterPassContextBase& pass) const noexcept {
    // The graph opened rendering on this pass's declared attachments
    // (ColorWrite<Res_HdrSceneColor>, DepthStencilWrite<Res_Depth>) before
    // calling here, with load/store chosen from the state table; it ends
    // rendering when the context goes away. Only the scene viewport is this
    // pass's own to state.
    pass.StateViewport(frame.viewport);

    auto&              ctx = frame;
    Vk::CommandEncoder encoder(pass.Cmd());
    {
        // Only fall back to direct blended forward draws when the A-buffer OIT
        // path is unavailable (e.g. device lacks fragmentStoresAndAtomics).
        if (!CanRunForwardOIT(forward, frame)) {
            for (size_t i = 0; i < ctx.execution.queues.Draws().size(); ++i) {
                const auto& drawCmd = ctx.execution.queues.Draws()[i];
                if (!IsForwardTransparent(drawCmd.instanceData.flags) || drawCmd.material == nullptr || drawCmd.material->pipeline == VK_NULL_HANDLE) {
                    continue;
                }
                const ObjectConstants push = {.instanceId = static_cast<uint32_t>(i), .isShadowPass = 0};
                SubmitDrawInstanced(encoder, drawCmd, static_cast<uint32_t>(i), push, ctx.meshShading);
            }
        }

        if (forward.particles.Valid() && !ctx.execution.queues.ParticleEmitters().empty()) {
            for (const auto& emitter: ctx.execution.queues.ParticleEmitters()) {
                if (!emitter.particleBuffer) {
                    continue;
                }

                const ParticleRenderPushConstants pc = {
                    .particleBufferAddr = emitter.particleBuffer.Get(),
                    .alignment          = emitter.params.alignment,
                    .textureIndex       = emitter.params.textureIndex
                };

                encoder.DrawInstanced<Shaders::Modules::ParticleRenderVS, Shaders::Modules::ParticleRenderPS>(
                    {.pipeline = forward.particles.Get(), .vertexCount = 6, .instanceCount = emitter.maxParticles, .firstVertex = 0, .firstInstance = 0}, pc
                );
            }
        }

        if (forward.line.Valid() && ctx.activeLineVertexCount > 0) {
            const LinePushConstants pc = {.viewProj = ctx.viewProj, .vertexBufferAddress = ctx.lineVbos.Address().Get()};

            encoder.DrawInstanced<Shaders::Modules::DebugLineVS, Shaders::Modules::DebugLinePS>(
                {.pipeline = forward.line.Get(), .vertexCount = ctx.activeLineVertexCount, .instanceCount = 1, .firstVertex = 0, .firstInstance = 0}, pc
            );
        }
    }
}

} // namespace ZHLN::Renderer::Passes
