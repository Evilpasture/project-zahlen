// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Render/GBufferSurface.hpp"
#include "Render/PassPayloads.hpp"
#include "Render/Passes/Compute.hpp"
#include "Render/Passes/Fullscreen.hpp"
#include "Render/Passes/AA/Resources.hpp"
#include "Render/Passes/AA/SMAA.hpp"
#include "Render/Passes/Culling/HiZGenerate.hpp"
#include "Render/Passes/Forward/Forward.hpp"
#include "Render/Passes/Forward/OpaqueSceneCopy.hpp"
#include "Render/Passes/Forward/TranslucentPre.hpp"
#include "Render/Passes/GBuffer/Background.hpp"
#include "Render/Passes/GBuffer/Decal.hpp"
#include "Render/Passes/GBuffer/Base.hpp"
#include "Render/Passes/GBuffer/Culling.hpp"
#include "Render/Passes/GBuffer/Resolve.hpp"
#include "Render/Passes/GBuffer/Viewmodel.hpp"
#include "Render/Passes/Lighting/Clustered.hpp"
#include "Render/Passes/Lighting/Emissive.hpp"
#include "Render/Passes/Lighting/Mip.hpp"
#include "Render/Passes/Lighting/RayTracing.hpp"
#include "Render/Passes/Lighting/Reflection.hpp"
#include "Render/Passes/Lighting/RTGIComposite.hpp"
#include "Render/Passes/Lighting/Shadow.hpp"
#include "Render/Passes/Lighting/SunShadowMask.hpp"
#include "Render/Passes/PostProcess/Bloom.hpp"
#include "Render/Passes/PostProcess/Resources.hpp"
#include "Render/Passes/PostProcess/TonemapBlit.hpp"
#include "Vulkan/Graph/RenderGraph.hpp"
#include <ShaderBindings.hpp>
#include <Zahlen/Render/GraphicsSettings.hpp>
#include <Zahlen/Render/View.hpp>
#include <utility>

namespace ZHLN::Renderer {

using SwapchainImage   = Vk::TypedImage<VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL>;
using SwapchainImageFn = FunctionRef<SwapchainImage() const>;

struct FrameGraphResources {
    MeshParticlePipelines& meshParticles;
    CullingResources&      culling;
    DecalResources&        decals;
    PostProcessResources&  post;
    ForwardResources&      forward;
    AntiAliasingResources& antiAliasing;
    CsgResources&          csg;

    template <AAMode Mode>
    [[nodiscard]] auto BuildFrameGraph(Frame& frame, const ScenePassPushConstants& pc, SwapchainImageFn getSwapchain) {
        using OpaqueReflectionPass      = Passes::Reflection<Passes::OpaqueSurface, Res_HdrSceneColor, "Reflection">;
        using TranslucentReflectionPass = Passes::Reflection<Passes::TranslucentSurface, Res_TransLighting, "TransReflection">;

        auto core = Vk::MakePassPack(
            Passes::Shadow {.particles = meshParticles, .frame = frame}, Passes::GBufferCulling {.cull = culling, .frame = frame},
            Passes::GBufferBase {.cull = culling, .frame = frame}, Passes::BackgroundGBuffer {.queues = frame.execution.queues, .viewport = frame.viewport, .meshShading = frame.meshShading},
            Passes::HiZGenerate {.cull = culling, .frame = frame}, Passes::GBufferResolveCulling {.cull = culling, .frame = frame},
            Passes::GBufferResolve {.cull = culling, .csg = csg, .particles = meshParticles, .frame = frame},
            Passes::Decal {.decals = decals, .queues = frame.execution.queues, .unjitteredViewProj = frame.unjitteredViewProj}, Passes::Viewmodel {.queues = frame.execution.queues, .viewport = frame.viewport, .meshShading = frame.meshShading}, Passes::TranslucentPre {.queues = frame.execution.queues, .viewport = frame.viewport, .meshShading = frame.meshShading},
            Passes::AODepthGenerate {.cull = culling, .frame = frame}, Passes::Compute<Passes::GTAODesc> {.frame = frame, .pc = pc},
            // Order matters: the mask must exist before ClusteredLighting reads it.
            Passes::SunShadowMask {.frame = frame}, Passes::ClusteredLighting {.post = post, .frame = frame, .pc = pc},
            Passes::RCGICascade {.frame = frame}, Passes::RTGIComposite {.frame = frame}, Passes::Emissive {.forward = forward, .queues = frame.execution.queues, .viewport = frame.viewport, .meshShading = frame.meshShading},
            Passes::LightingMip {.graphResources = frame.graphResources}, OpaqueReflectionPass {.frame = frame, .pc = pc}, TranslucentReflectionPass {.frame = frame, .pc = pc},
            Passes::ForwardOpaque {.forward = forward, .frame = frame}, Passes::OpaqueSceneCopy {.graphResources = frame.graphResources},
            Passes::ForwardOITClear {.forward = forward, .frame = frame}, Passes::ForwardTransparentCapture {.forward = forward, .frame = frame},
            Passes::ForwardResolve {.forward = forward, .frame = frame}, Passes::Forward {.forward = forward, .frame = frame}, Passes::Bloom {.frame = frame}
        );

        constexpr auto kFxaaPrepare = +[](Frame& frame) noexcept {
            const auto& inputColor = frame.graphResources.hdrSceneColor;
            const auto  rcpW       = 1.0f / static_cast<float>(inputColor.Extent().width);
            const auto  rcpH       = 1.0f / static_cast<float>(inputColor.Extent().height);

            return Passes::MakeFullscreenArgs(
                FXAAPushConstants {
                    .rcpFrameX        = rcpW,
                    .rcpFrameY        = rcpH,
                    .subpix           = frame.settings.antiAliasing.fxaaSubpix,
                    .edgeThreshold    = frame.settings.antiAliasing.fxaaEdgeThreshold,
                    .edgeThresholdMin = frame.settings.antiAliasing.fxaaEdgeThresholdMin,
                    ._pad             = 0.0f
                },
                Vk::Slot<"texInput">(Vk::Assume<Vk::ShaderRead<Res_HdrSceneColor>>(inputColor))
            );
        };

        auto aa = [&] {
            if constexpr (Mode == AAMode::FXAA) {
                return Vk::MakePassPack(
                    Passes::Fullscreen<
                        "FXAA", Shaders::Fxaa, Shaders::Modules::FxaaPS, Res_AccumCurrent, FXAAPushConstants, decltype(kFxaaPrepare), Res_HdrSceneColor> {
                        .frame = frame, .pipeline = antiAliasing.fxaa, .prepare = kFxaaPrepare
                    }
                );
            } else if constexpr (Mode == AAMode::SMAA) {
                return Vk::MakePassPack(
                    Passes::SMAAEdge {.aa = antiAliasing, .frame = frame}, Passes::SMAAWeight {.aa = antiAliasing, .frame = frame},
                    Passes::SMAABlend {.aa = antiAliasing, .frame = frame}
                );
            } else {
                return Vk::MakePassPack();
            }
        }();

        auto blit = Vk::MakePassPack(Passes::TonemapBlit<Mode> {.post = post, .frame = frame, .getSwapchainImage = getSwapchain});

        return (std::move(core) + std::move(aa) + std::move(blit)).BuildGraph();
    }
};

template <AAMode Mode>
using SceneGraphFor = decltype(std::declval<FrameGraphResources&>().template BuildFrameGraph<Mode>(
    std::declval<Frame&>(),
    std::declval<const ScenePassPushConstants&>(),
    std::declval<SwapchainImageFn>()
));

} // namespace ZHLN::Renderer
