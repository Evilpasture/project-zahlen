// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Render/Frame.hpp"
#include "Render/GraphBuild.hpp"
#include <Zahlen/Core/Reflection/Enums.hpp>
#include <Zahlen/Core/Reflection/Structs.hpp>
#include <Render/GraphDump.hpp>
#include <string_view>

// The graph resolves a tag by asking its owner, so these specializations must be
// declared in ZHLN::Vk while the tags they key on belong to the renderer. The
// owner is the Frame: its subsystem references are the explicit parameters
// the resolvers read (presentation for the depth target and scene target,
// execution for the target graph and accumulation history).
namespace ZHLN::Vk {

template <>
struct ResourceResolver<Renderer::Res_Depth> {
    [[nodiscard]] static constexpr auto Resolve(Renderer::Frame& frame) noexcept {
        return MakeRef<Renderer::Res_Depth>(frame.ActiveDepthTarget());
    }
};

template <>
struct ResourceResolver<Renderer::Res_ShadowMap> {
    [[nodiscard]] static constexpr auto Resolve(Renderer::Frame& frame) noexcept {
        return MakeRef<Renderer::Res_ShadowMap>(frame.execution.targets.Graph().shadowMap);
    }
};

template <>
struct ResourceResolver<Renderer::Res_TransLighting> {
    [[nodiscard]] static auto Resolve(Renderer::Frame& frame) noexcept -> ImageSlice {
        const auto& target = frame.execution.targets.Graph().transLightingTarget;

        return ImageSlice {target.image.Handle(), target.mipAttachmentViews[0], target.extent, Renderer::Res_TransLighting::format};
    }
};

template <>
struct ResourceResolver<Renderer::Res_LightingGI> {
    [[nodiscard]] static auto Resolve(Renderer::Frame& frame) noexcept -> ImageSlice {
        const auto& target = frame.execution.targets.Graph().lightingGI;

        return ImageSlice {target.image.Handle(), target.mipAttachmentViews[0], target.extent, Renderer::Res_LightingGI::format};
    }
};

template <>
struct ResourceResolver<Renderer::Res_AccumPrevious> {
    [[nodiscard]] static constexpr auto Resolve(Renderer::Frame& frame) noexcept {
        return MakeRef<Renderer::Res_AccumPrevious>(frame.execution.accumulationHistory.Previous());
    }
};

template <>
struct ResourceResolver<Renderer::Res_AccumCurrent> {
    [[nodiscard]] static constexpr auto Resolve(Renderer::Frame& frame) noexcept {
        return MakeRef<Renderer::Res_AccumCurrent>(frame.execution.accumulationHistory.Current());
    }
};

template <>
struct ResourceResolver<Renderer::Res_Swapchain> {
    [[nodiscard]] static constexpr auto Resolve(Renderer::Frame& frame) noexcept {
        return *frame.presentation.sceneTarget;
    }
};

} // namespace ZHLN::Vk

namespace ZHLN::Renderer {

namespace {

template <AAMode Mode>
void ExecuteSceneGraph(
    Frame& frame, VkCommandBuffer cmd, const SceneView& view, const GraphicsSettings& settings, SwapchainImageFn getSwapchain
) {
    FrameGraphResources graphRes {frame.features.meshParticles, frame.features.culling, frame.features.decals, frame.features.post,
                                  frame.features.forward, frame.features.antiAliasing, frame.features.csg};

    auto graph = graphRes.BuildFrameGraph<Mode>(
        frame,
        Slang::ScenePassPushConstants {
            .invViewProj = view.invViewProjMatrix,
            .viewProj    = view.viewProjMatrix,
            .camPos      = {view.worldPosition.x, view.worldPosition.y, view.worldPosition.z, view.time},
            .giMode      = settings.post.mode,
            .aoRadius    = settings.post.aoRadius,
            .aoBias      = settings.post.aoBias,
            .aoPower     = settings.post.aoPower,
            .giIntensity = settings.post.giIntensity,
            .giSamples   = settings.post.giSamples,
            .enableSSR   = settings.post.enableSSR,
            .enableRTR =
                (frame.tlasAddresses && (settings.rayTracing.enableReflections || settings.rayTracing.enableShadows)) ? 1 : 0,
        },
        getSwapchain
    );

    typename decltype(graph)::Binder binder;
    binder.AutoBind(frame);

    auto* diagnostics = frame.device.diagnostics.gpuDiagnostics.IsActive() ? &frame.device.diagnostics.gpuDiagnostics : nullptr;
    graph.Execute(cmd, binder, frame.inFlight, &frame.device.diagnostics.gpuProfiler, diagnostics, &frame.execution);
}

void DispatchAAMode(
    Frame& frame, VkCommandBuffer cmd, AAMode mode, const SceneView& view, const GraphicsSettings& settings, SwapchainImageFn getSwapchain
) {
    Reflect::DispatchEnum(mode, [&]<AAMode Val>() { ExecuteSceneGraph<Val>(frame, cmd, view, settings, getSwapchain); });
}

} // namespace

void FrameExecution::RecordSceneFrame(
    Frame& frame, Vk::CommandBuffer<Vk::QueueTags::Graphics> cmd, const SceneView& view, const GraphicsSettings& sceneSettings
) {
    auto getSwapchainImage = [&]() -> SwapchainImage { return frame.presentation.sceneTarget->Assume<VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL>(); };

    DispatchAAMode(frame, cmd, sceneSettings.antiAliasing.mode, view, sceneSettings, getSwapchainImage);
}

auto GetRenderGraphDump(AAMode currentMode) noexcept -> std::string_view {
    using enum AAMode;
    using Vk::Debug::GraphVisualizer;

    static constexpr auto vis_smaa = GraphVisualizer<SceneGraphFor<SMAA>>::Visualize();
    static constexpr auto vis_fxaa = GraphVisualizer<SceneGraphFor<FXAA>>::Visualize();
    static constexpr auto vis_none = GraphVisualizer<SceneGraphFor<None>>::Visualize();

    switch (currentMode) {
        case SMAA:
            return vis_smaa.string_view();
        case FXAA:
            return vis_fxaa.string_view();
        case None:
            return vis_none.string_view();
    }
    return "Not implemented.";
}

} // namespace ZHLN::Renderer
