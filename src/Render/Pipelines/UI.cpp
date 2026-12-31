// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Render/Pipelines/UI.hpp"
#include "Render/FeatureBank.hpp"
#include "Render/Frame.hpp"
#include "Render/FrameExecution.hpp"
#include "Render/PresentationState.hpp"
#include <span>
#include <Render/Outcome.hpp>

namespace ZHLN::Renderer::Pipelines {

namespace {

using LdrImage = Vk::TypedImage<VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, Vk::Format::R8G8B8A8_UNorm>;
static_assert(std::same_as<decltype(std::declval<Vk::ImageSlice>().MatchFormat<Vk::Format::R8G8B8A8_UNorm,
                                                                                 VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL>()),
                           std::optional<LdrImage>>);
using LdrPass = decltype(Vk::DynamicPass(VkExtent2D {}).AddColor(std::declval<LdrImage>()));
static_assert(std::same_as<LdrPass, UIColorPass<Vk::Format::R8G8B8A8_UNorm>>);
static_assert(!std::is_constructible_v<LdrImage, VkImage, VkImageView, VkExtent3D, VkImageAspectFlags, const Vk::ImageView&>);
static_assert(!std::is_constructible_v<LdrImage, VkImage, VkImageView, VkExtent3D, VkImageAspectFlags, const Vk::ImageView*>);
static_assert(!std::is_constructible_v<LdrImage, Vk::ImageSlice>);
static_assert(!std::is_constructible_v<LdrPass, VkExtent2D>);
static_assert(!std::is_constructible_v<LdrPass, UIColorPass<Vk::Format::R8G8B8A8_SRGB>&&>);

template <typename Target, typename Pipeline>
concept CanBindUI = Vk::Format::IsFormat<Target> && Vk::Format::IsFormat<Pipeline> &&
    requires(const UIColorPass<Target>& pass, VkCommandBuffer cmd,
             const Vk::TypedPipeline<1, false, Vk::AttachmentFormats<Vk::Format::Undefined, Pipeline>>& pipeline) {
        pass.Bind(cmd, pipeline);
    };
static_assert(CanBindUI<Vk::Format::R8G8B8A8_UNorm, Vk::Format::R8G8B8A8_UNorm>);
static_assert(!CanBindUI<Vk::Format::R8G8B8A8_UNorm, Vk::Format::R8G8B8A8_SRGB>);

template <typename Pass, typename Pipeline>
concept CanBindPass = requires(const Pass& pass, VkCommandBuffer cmd, const Pipeline& pipeline) { pass.Bind(cmd, pipeline); };
using DepthImage = Vk::TypedImage<VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, Vk::Format::D32_SFloat_S8_UInt>;
using LdrDepthPass = decltype(std::declval<LdrPass>().AddDepth(std::declval<DepthImage>()));
using LdrDepthPipeline =
    Vk::TypedPipeline<1, true, Vk::AttachmentFormats<Vk::Format::D32_SFloat_S8_UInt, Vk::Format::R8G8B8A8_UNorm>>;
static_assert(CanBindPass<LdrDepthPass, LdrDepthPipeline>);
static_assert(!CanBindPass<LdrDepthPass,
                          Vk::TypedPipeline<1, false, Vk::AttachmentFormats<Vk::Format::Undefined, Vk::Format::R8G8B8A8_UNorm>>>);
using MixedPass = decltype(std::declval<LdrPass>().AddColor(
    std::declval<Vk::TypedImage<VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, Vk::Format::R8G8B8A8_SRGB>>()
));
static_assert(!CanBindPass<MixedPass, Vk::TypedPipeline<2, false,
                         Vk::AttachmentFormats<Vk::Format::Undefined, Vk::Format::R8G8B8A8_SRGB, Vk::Format::R8G8B8A8_UNorm>>>);

using BuiltLdrPipeline = decltype(std::declval<Vk::PipelineBuilder<>>()
    .ColorFormats<Vk::Format::R8G8B8A8_UNorm>().NoDepth().Build(std::declval<VkDevice>()));
static_assert(std::same_as<typename BuiltLdrPipeline::value_type,
                           Vk::TypedPipeline<1, false, Vk::AttachmentFormats<Vk::Format::Undefined, Vk::Format::R8G8B8A8_UNorm>>>);
static_assert(!std::is_constructible_v<typename BuiltLdrPipeline::value_type, Vk::Pipeline&&>);
using RuntimePipeline = decltype(std::declval<Vk::PipelineBuilder<>>()
    .ColorFormats(std::declval<std::span<const VkFormat, 1>>()).NoDepth().Build(std::declval<VkDevice>()));
static_assert(std::same_as<typename RuntimePipeline::value_type, Vk::TypedPipeline<1, false>>);

[[nodiscard]] auto ConfigureViewport(Vk::DynamicPass<0, false> pass, const ViewportRect& viewport) noexcept -> Vk::DynamicPass<0, false> {
    if (viewport.width > 0 && viewport.height > 0) {
        return Vk::DynamicPass<0, false>(std::move(pass).Viewport(
            static_cast<float>(viewport.x), static_cast<float>(viewport.y), static_cast<float>(viewport.width), static_cast<float>(viewport.height)
        ));
    }
    return pass;
}

}

auto UI::Execute(
    PresentationState& presentation, bool frameOpen, uint64_t frameSerial, ResourceStore& resources, Renderer::UI& uiRenderer, Diagnostics& diagnostics,
    const UIView& view, UIDrawData uiData, const TargetKey& targetKey
) noexcept -> FrameOutcome<FrameSkipped> {
    if (uiData.Empty()) {
        return FrameSkipped {};
    }

    auto resolved = presentation.ResolveTarget(
        targetKey, frameOpen, frameSerial, resources
    );
    if (!resolved) {
        return std::unexpected(resolved.error());
    }
    auto& target = *resolved;
    if (!target.image.Valid()) {
        return std::unexpected(DestinationError::ExpiredFrameTarget);
    }
    if (!uiRenderer.SupportsFormat(target.image.format)) {
        return std::unexpected(DestinationError::UnsupportedColorFormat);
    }

    const VkCommandBuffer cmd = target.recorder.Handle();
    presentation.destinations.SetActive(target.window.id);

    const bool   firstTouch   = target.layout == Vk::AttachmentLayout::Undefined;
    const auto   sourceLayout = Vk::ToVkImageLayout(target.layout);
    if (sourceLayout != Vk::ToVkImageLayout(Vk::AttachmentLayout::ColorAttachment)) {
        target.image.Transition(
            cmd,
            sourceLayout,
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
            VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT
        );
    }

    const VkExtent2D extent = target.image.Extent2D();
    auto Draw = [&](const auto& image, auto&& record) -> FrameOutcome<FrameSkipped> {
        const auto pass = ConfigureViewport(Vk::DynamicPass(extent), view.viewport)
            .AddColor(image, firstTouch ? Vk::ColorOp::Clear(ZHLN::Color4 {.r = 0.0F, .g = 0.0F, .b = 0.0F, .a = 1.0F}) : Vk::ColorOp::Load());
        pass.Execute(cmd, [&]() {
            Vk::CommandEncoder encoder(cmd);
            record(pass, encoder);
        });
        target.layout = Vk::AttachmentLayout::ColorAttachment;
        target.drawn = true;
        diagnostics.ResetUnwrittenTargetWarning();
        return std::nullopt;
    };

    auto DrawTyped = [&]<Vk::Format::IsFormat FormatTag>() -> FrameOutcome<FrameSkipped> {
        auto image = target.image.MatchFormat<FormatTag, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL>();
        if (!image) {
            return std::unexpected(DestinationError::UnsupportedColorFormat);
        }
        return Draw(*image, [&](const auto& pass, Vk::CommandEncoder& encoder) {
            uiRenderer.Record<FormatTag>(pass, encoder, extent.width, extent.height, view.frameIndex, uiData);
        });
    };

    switch (target.image.format) {
        // The switch is on the runtime VkFormat (the target's actual format);
        // only what it instantiates is a tag.
        case VK_FORMAT_B8G8R8A8_SRGB:  return DrawTyped.template operator()<Vk::Format::B8G8R8A8_SRGB>();
        case VK_FORMAT_B8G8R8A8_UNORM: return DrawTyped.template operator()<Vk::Format::B8G8R8A8_UNorm>();
        case VK_FORMAT_R8G8B8A8_SRGB:  return DrawTyped.template operator()<Vk::Format::R8G8B8A8_SRGB>();
        case VK_FORMAT_R8G8B8A8_UNORM: return DrawTyped.template operator()<Vk::Format::R8G8B8A8_UNorm>();
        case VK_FORMAT_R16G16B16A16_SFLOAT:
            return DrawTyped.template operator()<Vk::Format::R16G16B16A16_SFloat>();
        default:

            return Draw(target.image.Assume<VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL>(),
                        [&](const auto&, Vk::CommandEncoder& encoder) {
                            uiRenderer.RecordFallback(encoder, extent.width, extent.height, view.frameIndex, target.image.format, uiData);
                        });
    }
}

}
