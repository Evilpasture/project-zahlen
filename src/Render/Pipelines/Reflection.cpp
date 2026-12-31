// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Render/Pipelines/Reflection.hpp"
#include "Render/GBufferSurface.hpp"
#include "Render/Frame.hpp"
#include "Render/Renderer.hpp"
#include "Render/Passes/Lighting/ReflectionInputs.hpp"
#include <ShaderBindings.hpp>

namespace ZHLN::Renderer::Pipelines {

void Reflection::Dispatch(
    Frame&                         frame,
    Vk::RasterPassContextBase&           ctx,
    const Passes::GBufferSurface&        surface,
    const Slang::ScenePassPushConstants& pc
) const noexcept {
    const Passes::ReflectionInputs inputs = Passes::GatherReflectionInputs(
        frame.bindings.iblPayload.prefilteredImage.View(), frame.bindings.iblPayload.visualSkyImage.View(), frame.bindings.iblPayload.brdfLutImage.View(),
        frame.resources.textureManager.View(kFallbackBlackTextureIndex),
        (frame.device.ctx.RayTracingSupported() && frame.tlasAddresses != nullptr) ? frame.tlasAddresses.Get() : 0
    );

    // The Set-1 scene mappings resolve through push-address sources, and the
    // heap tables behind scene.materialSamplers / scene.globalTextures: both are
    // state of the command stream this draw records into, established once when
    // that stream began (PresentationState::AcquireTarget), never per draw.

    const auto block = frame.heaps.WriteHeapParameters<Shaders::Reflection>(
        pass.heapBindings, Vk::Slot<"texInput">(Vk::Assume<Vk::ShaderRead<Res_SceneColor>>(frame.graphResources.sceneColor)),
        Vk::Slot<"texDepth">(surface.depth), Vk::Slot<"texNormalRoughness">(surface.normals),
        Vk::Slot<"texEnvMap">(inputs.prefiltered),
        Vk::Slot<"texSkyEquirect">(inputs.visualSky), Vk::Slot<"frame">(frame.frameUniformBuffers), Vk::Slot<"brdfLUT">(inputs.brdfLut),
        Vk::Slot<"texLighting">(Vk::Assume<Vk::ShaderRead<Res_LightingGI>>(frame.graphResources.lightingGI)),
        Vk::Slot<"texLightingAo">(Vk::Assume<Vk::ShaderRead<Res_LightingAo>>(frame.graphResources.lightingAo)),
        Vk::Slot<"texVoxelIntegrated">(Vk::Assume<Vk::ShaderReadGeneral<Res_VoxelInt>>(frame.graphResources.voxelIntegrated)),
        Vk::Slot<"g_instances">(frame.instanceDataBuffers), Vk::Slot<"tlas">(inputs.tlas),
        Vk::Slot<"texRcgiProbes">(Vk::Assume<Vk::ShaderRead<Res_RcgiProbes>>(frame.graphResources.rcgiProbes)),
        Vk::Slot<"texRcgiCascade0">(Vk::Assume<Vk::ShaderRead<Res_RcgiCascadeA>>(frame.graphResources.rcgiCascadeA))
    );

    // Typestate: From proves the variant's bounds and validity, Create the
    // non-zero heap push -- ExecuteHeap cannot be reached with anything else.
    if (const auto active = Vk::ActivePipeline::From(pass.pipelines, Passes::ReflectionVariant(frame.settings.post.enableSSR, frame.settings.rayTracing.enableReflections, frame.device.ctx.RayTracingSupported()))) {
        if (const auto heap = Vk::BoundHeapPass::Create(pass.heapBindings.indexPushOffset, block.slot)) {
            pass.ExecuteHeap<Shaders::Modules::ReflectionPS, Shaders::Modules::ReflectionNortPS>(ctx, *active, *heap, pc);
        }
    }
}

} // namespace ZHLN::Renderer::Pipelines
