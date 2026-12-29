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
    FrameExecution& execution,
    FeatureBank&    features,
    VkCommandBuffer cmd,
    const SceneView&        view,
    const GraphicsSettings& settings,
    SwapchainImageFn        getSwapchain
) {
    // The frame this graph records into: the slot it occupies in the
    // frames-in-flight storage, and the state it was settled with. It outlives
    // every pass below because it is a local of the recording, not a member of
    // the renderer.
    Frame frame {execution.device, execution.bindings, execution.resources, execution.presentation, execution, features, execution.presentation.presenter.frameIndex};

    FrameGraphResources graphRes {features.meshParticles, features.culling, features.decals, features.post, features.forward, features.antiAliasing, features.csg};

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
                (execution.frames.tlasAddresses[execution.presentation.presenter.frameIndex] && (settings.rayTracing.enableReflections || settings.rayTracing.enableShadows)) ? 1 : 0,
        },
        getSwapchain
    );

    typename decltype(graph)::Binder binder;
    binder.AutoBind(frame);

    auto* diagnostics = execution.device.diagnostics.gpuDiagnostics.IsActive() ? &execution.device.diagnostics.gpuDiagnostics : nullptr;
    graph.Execute(cmd, binder, execution.presentation.presenter.frameIndex, &execution.device.diagnostics.gpuProfiler, diagnostics, &execution);
}

void DispatchAAMode(
    FrameExecution&         execution,
    FeatureBank&            features,
    VkCommandBuffer         cmd,
    AAMode                  mode,
    const SceneView&        view,
    const GraphicsSettings& settings,
    SwapchainImageFn        getSwapchain
) {
    Reflect::DispatchEnum(mode, [&]<AAMode Val>() { ExecuteSceneGraph<Val>(execution, features, cmd, view, settings, getSwapchain); });
}

} // namespace

void FrameExecution::RecordSceneFrame(
    FeatureBank& features, Vk::CommandBuffer<Vk::QueueTags::Graphics> cmd, const SceneView& view, const GraphicsSettings& sceneSettings
) {
    auto getSwapchainImage = [&]() -> SwapchainImage { return presentation.sceneTarget->Assume<VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL>(); };

    DispatchAAMode(*this, features, cmd, sceneSettings.antiAliasing.mode, view, sceneSettings, getSwapchainImage);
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
