// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "render/GBufferSurface.hpp"
#include "render/PassPayloads.hpp"
#include "render/passes/ComputePass.hpp"
#include "render/passes/FullscreenPass.hpp"
#include "render/passes/aa/AntiAliasingResources.hpp"
#include "render/passes/aa/SMAAPasses.hpp"
#include "render/passes/culling/HiZGeneratePass.hpp"
#include "render/passes/forward/ForwardPass.hpp"
#include "render/passes/forward/OpaqueSceneCopyPass.hpp"
#include "render/passes/forward/TranslucentPrePass.hpp"
#include "render/passes/gbuffer/BackgroundGBufferPass.hpp"
#include "render/passes/gbuffer/DecalPass.hpp"
#include "render/passes/gbuffer/GBufferBasePass.hpp"
#include "render/passes/gbuffer/GBufferCullingPass.hpp"
#include "render/passes/gbuffer/GBufferResolvePass.hpp"
#include "render/passes/gbuffer/ViewmodelPass.hpp"
#include "render/passes/lighting/ClusteredLightingPass.hpp"
#include "render/passes/lighting/EmissivePass.hpp"
#include "render/passes/lighting/LightingMipPass.hpp"
#include "render/passes/lighting/RayTracingPasses.hpp"
#include "render/passes/lighting/ReflectionPass.hpp"
#include "render/passes/lighting/RtgiCompositePass.hpp"
#include "render/passes/lighting/ShadowPass.hpp"
#include "render/passes/lighting/SunShadowMaskPass.hpp"
#include "render/passes/postprocess/BloomPass.hpp"
#include "render/passes/postprocess/PostProcessResources.hpp"
#include "render/passes/postprocess/TonemapBlitPass.hpp"
#include "vulkan/graph/RenderGraph.hpp"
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
    [[nodiscard]] auto BuildFrameGraph(RenderFrame& frame, const ScenePassPushConstants& pc, SwapchainImageFn getSwapchain) {
        using OpaqueReflectionPass      = Passes::ReflectionPass<Passes::OpaqueSurface, Res_HdrSceneColor, "Reflection">;
        using TranslucentReflectionPass = Passes::ReflectionPass<Passes::TranslucentSurface, Res_TransLighting, "TransReflection">;

        auto core = Vk::MakePassPack(
            Passes::ShadowPass {.particles = meshParticles, .frame = frame}, Passes::GBufferCullingPass {.cull = culling, .frame = frame},
            Passes::GBufferBasePass {.cull = culling, .frame = frame}, Passes::BackgroundGBufferPass {.frame = frame},
            Passes::HiZGeneratePass {.cull = culling, .frame = frame}, Passes::GBufferResolveCullingPass {.cull = culling, .frame = frame},
            Passes::GBufferResolvePass {.cull = culling, .csg = csg, .particles = meshParticles, .frame = frame},
            Passes::DecalPass {.decals = decals, .frame = frame}, Passes::ViewmodelPass {.frame = frame}, Passes::TranslucentPrePass {.frame = frame},
            Passes::AoDepthGeneratePass {.cull = culling, .frame = frame}, Passes::ComputePass<Passes::GtaoDesc> {.frame = frame, .pc = pc},
            // Order matters: the mask must exist before ClusteredLightingPass reads it.
            Passes::SunShadowMaskPass {.frame = frame}, Passes::ClusteredLightingPass {.post = post, .frame = frame, .pc = pc},
            Passes::RcgiCascadePass {.frame = frame}, Passes::RtgiCompositePass {.frame = frame}, Passes::EmissivePass {.forward = forward, .frame = frame},
            Passes::LightingMipPass {.frame = frame}, OpaqueReflectionPass {.frame = frame, .pc = pc}, TranslucentReflectionPass {.frame = frame, .pc = pc},
            Passes::OpaqueSceneCopyPass {.frame = frame}, Passes::ForwardPass {.forward = forward, .frame = frame}, Passes::BloomPass {.frame = frame}
        );

        constexpr auto kFxaaPrepare = +[](RenderFrame& frame) noexcept {
            const auto& inputColor = frame.graphResources.hdrSceneColor;
            const auto  rcpW       = 1.0f / static_cast<float>(inputColor.extent.width);
            const auto  rcpH       = 1.0f / static_cast<float>(inputColor.extent.height);

            return Passes::MakeFullscreenPassArgs(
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
                    Passes::FullscreenPass<
                        "FXAA", Shaders::Fxaa, Shaders::Modules::FxaaPS, Res_AccumCurrent, FXAAPushConstants, decltype(kFxaaPrepare), Res_HdrSceneColor> {
                        .frame = frame, .pipeline = antiAliasing.fxaa, .prepare = kFxaaPrepare
                    }
                );
            } else if constexpr (Mode == AAMode::SMAA) {
                return Vk::MakePassPack(
                    Passes::SmaaEdgePass {.aa = antiAliasing, .frame = frame}, Passes::SmaaWeightPass {.aa = antiAliasing, .frame = frame},
                    Passes::SmaaBlendPass {.aa = antiAliasing, .frame = frame}
                );
            } else {
                return Vk::MakePassPack();
            }
        }();

        auto blit = Vk::MakePassPack(Passes::TonemapBlitPass<Mode> {.post = post, .frame = frame, .getSwapchainImage = getSwapchain});

        return (std::move(core) + std::move(aa) + std::move(blit)).BuildGraph();
    }
};

template <AAMode Mode>
using SceneGraphFor = decltype(std::declval<FrameGraphResources&>().template BuildFrameGraph<Mode>(
    std::declval<RenderFrame&>(),
    std::declval<const ScenePassPushConstants&>(),
    std::declval<SwapchainImageFn>()
));

} // namespace ZHLN::Renderer
