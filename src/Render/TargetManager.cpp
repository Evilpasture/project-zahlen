// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Render/TargetManager.hpp"
#include <Zahlen/Core/Reflection/Structs.hpp>
#include <Core/EngineLog.hpp>
#include <algorithm>
#include <array>
#include <Core/ErrorCode.hpp>

namespace ZHLN::Renderer {

auto TargetManager::CreateCascadeViews(VkDevice device, const Vk::Image& image) const -> std::expected<ZHLN::Array<Vk::AttachmentView>, ErrorCode> {
    ZHLN::Array<Vk::AttachmentView> out;
    out.resize(kCascades);
    for (uint32_t i = 0; i < kCascades; ++i) {
        auto view_res = image.CreateAttachmentView(device, VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, i, 1, VK_IMAGE_VIEW_TYPE_2D_ARRAY);
        if (!view_res) {
            return std::unexpected(view_res.error());
        }
        out[i] = std::move(*view_res);
    }
    return out;
}

auto TargetManager::Recreate(VkExtent2D ext, VkExtent3D voxelExtent) -> std::expected<void, ErrorCode> {
    std::expected<void, ErrorCode> result {};
    Reflect::ForEachField(_graph, [&]<typename TargetT>(TargetT& rt) {
        if (!result)
            return;
        using Resource = typename TargetT::TagType;
        if constexpr (Resource::is_swapchain || std::is_same_v<Resource, Res_ShadowAtlas> || std::is_same_v<Resource, Res_ShadowMap>) {
            return; // The swapchain and shadow dimensions have independent owners.
        } else {
            VkExtent2D     requested = ext;
            Vk::ImageUsage extra     = Vk::ImageUsage::None;
            if constexpr (std::is_same_v<Resource, Res_RcgiProbes>) {
                const uint32_t alignedW = std::max(32u, (requested.width + 31u) & ~31u);
                const uint32_t alignedH = std::max(32u, (requested.height + 31u) & ~31u);
                requested               = {alignedW / 2u, alignedH / 4u};
                extra |= Vk::ImageUsage::Storage | Vk::ImageUsage::TransferDst;
            } else if constexpr (std::is_same_v<Resource, Res_RcgiCascadeA> || std::is_same_v<Resource, Res_RcgiCascadeB>) {
                requested = {
                    std::max(32u, (requested.width + 31u) & ~31u),
                    std::max(32u, (requested.height + 31u) & ~31u),
                };
                extra |= Vk::ImageUsage::Storage | Vk::ImageUsage::TransferDst;
            }
            // OpaqueSceneCopy and CaptureFrame transition this image to
            // TRANSFER_SRC to copy out the composited HDR scene color, and
            // ForwardResolve writes the resolved transparent stack via storage image.
            if constexpr (std::is_same_v<Resource, Res_HdrSceneColor>) {
                extra |= Vk::ImageUsage::TransferSrc | Vk::ImageUsage::Storage;
            }
            if constexpr (
                std::is_same_v<Resource, Res_LightingGI> || std::is_same_v<Resource, Res_HiZ> || std::is_same_v<Resource, Res_AoDepth> ||
                std::is_same_v<Resource, Res_SunShadowMask> || std::is_same_v<Resource, Res_SunShadowMaskScratch>
            ) {
                // The sun shadow mask and its bilateral ping-pong scratch are
                // full-resolution and written by compute dispatches, so
                // scale_divisor cannot give them STORAGE the way it does for
                // Res_Ao; they have to ask for it here.
                extra |= Vk::ImageUsage::Storage;
            }
            if constexpr (std::is_same_v<Resource, Res_SunShadowMask>) {
                // The mask is also cleared once to 1.0 at RecordInitialLayouts
                // (see the sun-shadow clear there), and vkCmdClearColorImage
                // requires TRANSFER_DST.
                extra |= Vk::ImageUsage::TransferDst;
            }
            auto created = TargetT::Create(_allocator, _ctx.Device(), requested, voxelExtent, extra);
            if (!created) {
                result = std::unexpected(created.error());
                return;
            }
            rt.Destroy(_allocator);
            rt = std::move(*created);
        }
    });
    return result;
}

auto TargetManager::InitShadows() -> std::expected<void, ErrorCode> {
    const VkExtent2D cascadeExt = {.width = kShadowResolution, .height = kShadowResolution};
    const VkExtent2D atlasExt   = {.width = kShadowAtlasSize, .height = kShadowAtlasSize};

    auto sm_res = Vk::RenderTarget<Res_ShadowMap>::Create(
        _allocator, _ctx.Device(), cascadeExt, {.usage = Vk::ImageUsage::DepthStencilAttachment | Vk::ImageUsage::Sampled, .arrayLayers = kCascades}
    );
    if (!sm_res) {
        return std::unexpected(sm_res.error());
    }

    _shadowCascadeViews.clear();
    _graph.shadowMap.Destroy(_allocator);
    _graph.shadowMap = std::move(*sm_res);

    auto smp_res = Vk::RenderTarget<Res_ShadowMap>::Create(
        _allocator, _ctx.Device(), cascadeExt, {.usage = Vk::ImageUsage::DepthStencilAttachment | Vk::ImageUsage::Sampled, .arrayLayers = kCascades}
    );
    if (!smp_res) {
        return std::unexpected(smp_res.error());
    }
    _shadowCascadeViewsPrev.clear();
    _shadowMapPrev.Destroy(_allocator);
    _shadowMapPrev = std::move(*smp_res);

    if (auto r = CreateCascadeViews(_ctx.Device(), _graph.shadowMap.image); !r) {
        return std::unexpected(r.error());
    } else {
        _shadowCascadeViews = std::move(*r);
    }
    if (auto r = CreateCascadeViews(_ctx.Device(), _shadowMapPrev.image); !r) {
        return std::unexpected(r.error());
    } else {
        _shadowCascadeViewsPrev = std::move(*r);
    }
    for (uint32_t i = 0; i < kCascades; ++i) {
        if (!_shadowCascadeViews[i].Valid() || !_shadowCascadeViewsPrev[i].Valid()) [[unlikely]] {
            return std::unexpected(Vk::AttachmentViewCreationError::CreationFailed);
        }
    }

    auto sa_res = Vk::RenderTarget<Res_ShadowAtlas>::Create(
        _allocator, _ctx.Device(), atlasExt, {.usage = Vk::ImageUsage::DepthStencilAttachment | Vk::ImageUsage::Sampled}
    );
    if (!sa_res) [[unlikely]] {
        return std::unexpected(sa_res.error());
    }
    _shadowAtlasView = {};
    _graph.shadowAtlas.Destroy(_allocator);
    _graph.shadowAtlas = std::move(*sa_res);

    auto atlas_res = _graph.shadowAtlas.image.CreateAttachmentView(_ctx.Device(), VK_IMAGE_ASPECT_DEPTH_BIT);
    if (!atlas_res) {
        return std::unexpected(atlas_res.error());
    }
    _shadowAtlasView = std::move(*atlas_res);

    if (!_shadowAtlasView.Valid()) [[unlikely]] {
        return std::unexpected(Vk::AttachmentViewCreationError::CreationFailed);
    }

    if (auto immediate = Vk::ExecuteImmediate(
            _ring,
            [&](VkCommandBuffer cmd) -> void {
                const std::array shadows = {_graph.shadowMap.View(), _shadowMapPrev.View(), _graph.shadowAtlas.View()};
                for (const auto& view: shadows) {
                    view.DiscardTo<VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL>(cmd);
                    view.Transition<VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL>(cmd);
                }
            }
        );
        !immediate) [[unlikely]] {
        return std::unexpected(immediate.error());
    }

    return {};
}

auto TargetManager::ResizeShadows(uint32_t resolution) noexcept -> std::expected<void, ErrorCode> {
    auto* device = _ctx.Device();

    // The idle wait used to be funnelled through transform_error(), which turned
    // every failure -- device loss included -- into RecreationFailed. The caller
    // could then not tell "the GPU is gone" from "this resolution was rejected",
    // and treated a dead device as a bad setting. The code now survives intact:
    // WaitIdle already reports QueueError::DeviceLost when that is the cause.
    if (auto idle = Vk::WaitIdle(device); !idle) {
        return std::unexpected(idle.error());
    }

    const VkExtent2D ext = {.width = resolution, .height = resolution};

    auto sm_res = Vk::RenderTarget<Res_ShadowMap>::Create(
        _allocator, _ctx.Device(), ext, {.usage = Vk::ImageUsage::DepthStencilAttachment | Vk::ImageUsage::Sampled, .arrayLayers = kCascades}
    );
    if (!sm_res) {
        return std::unexpected(sm_res.error());
    }
    auto smp_res = Vk::RenderTarget<Res_ShadowMap>::Create(
        _allocator, _ctx.Device(), ext, {.usage = Vk::ImageUsage::DepthStencilAttachment | Vk::ImageUsage::Sampled, .arrayLayers = kCascades}
    );
    if (!smp_res) {
        sm_res->Destroy(_allocator);
        return std::unexpected(smp_res.error());
    }

    _shadowCascadeViews.clear();
    _shadowCascadeViewsPrev.clear();
    _graph.shadowMap.Destroy(_allocator);
    _shadowMapPrev.Destroy(_allocator);
    _graph.shadowMap = std::move(*sm_res);
    _shadowMapPrev   = std::move(*smp_res);

    if (auto r = CreateCascadeViews(_ctx.Device(), _graph.shadowMap.image); !r) {
        return std::unexpected(r.error());
    } else {
        _shadowCascadeViews = std::move(*r);
    }
    if (auto r = CreateCascadeViews(_ctx.Device(), _shadowMapPrev.image); !r) {
        return std::unexpected(r.error());
    } else {
        _shadowCascadeViewsPrev = std::move(*r);
    }

    if (auto immediate = Vk::ExecuteImmediate(
            _ring,
            [&](VkCommandBuffer cmd) -> void {
                const std::array shadows = {_graph.shadowMap.View(), _shadowMapPrev.View()};
                for (const auto& view: shadows) {
                    view.DiscardTo<VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL>(cmd);
                    view.Transition<VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL>(cmd);
                }
            }
        );
        !immediate) [[unlikely]] {
        return std::unexpected(immediate.error());
    }

    Log("Shadow map dynamically resized on the GPU to {}x{}", resolution, resolution);
    return {};
}

void TargetManager::RecordInitialLayouts(VkCommandBuffer cmd) const noexcept {
    Vk::ClearColorAndTransition<VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL>(
        cmd, Color4 {0.0f, 0.0f, 0.0f, 0.0f}, _graph.voxelMedia, _graph.voxelLight, _graph.voxelIntegrated
    );

    const std::array colorTargets = {
        _graph.sceneColor.View(),       _graph.velocityBuffer.View(),     _graph.normalRoughnessBuffer.View(),
        _graph.bakedMask.View(),        _graph.hdrSceneColor.View(),      _graph.lightingTarget.View(),
        _graph.lightingGI.View(),       _graph.lightingAo.View(),         _graph.smaaEdgeTarget.View(),
        _graph.smaaWeightTarget.View(), _graph.transNormalBuffer.View(),  _graph.transAnisotropyBuffer.View(),
        _graph.transSheenBuffer.View(), _graph.transLightingTarget.View(),
    };
    std::array<Vk::ImageBarrier, colorTargets.size()> toColor {};
    std::array<Vk::ImageBarrier, colorTargets.size()> toRead {};
    for (size_t i = 0; i < colorTargets.size(); ++i) {
        toColor[i] = Vk::ImageBarrier::DiscardTo<VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL>(colorTargets[i]);
        toRead[i]  = Vk::ImageBarrier::Transition<VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL>(colorTargets[i]);
    }
    Vk::ImageBarrier::Record(cmd, toColor);
    Vk::ImageBarrier::Record(cmd, toRead);

    const std::array generalTargets = {
        _graph.bloomThresholdTarget.View(), _graph.bloomDown1.View(),       _graph.bloomDown2.View(), _graph.bloomDown3.View(),
        _graph.bloomUp2.View(),             _graph.bloomUp1.View(),         _graph.bloomFinalTarget.View(), _graph.rcgiProbes.View(),
        _graph.rcgiCascadeA.View(),         _graph.rcgiCascadeB.View(),     _graph.sunShadowMaskScratch.View(),
    };
    std::array<Vk::ImageBarrier, generalTargets.size()> toGeneral {};
    for (size_t i = 0; i < generalTargets.size(); ++i) {
        toGeneral[i] = Vk::ImageBarrier::DiscardTo<VK_IMAGE_LAYOUT_GENERAL>(generalTargets[i]);
    }
    Vk::ImageBarrier::Record(cmd, toGeneral);

    _graph.transDepthBuffer.DiscardTo<VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL>(cmd);
    _graph.transDepthBuffer.Transition<VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL>(cmd);

    Vk::ClearColorAndTransition(cmd, _graph.hizMap, 1.0f);
    // The sun shadow mask clears to 1.0 -- "nothing occluded the sun" -- and not
    // to the graph's default opaque black. A frame that skips the mask dispatch
    // (full bright, a sun with no intensity, a scene-less frame) then reads an
    // unshadowed sun instead of a blacked-out one, and so does the first frame
    // after a resize, before the dispatch has run at the new extent. This is a
    // clear, not a per-frame fill: the dispatch overwrites every texel it owns.
    Vk::ClearColorAndTransition<VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL>(
        cmd, _graph.sunShadowMask, Color4 {.r = 1.0f, .g = 1.0f, .b = 1.0f, .a = 1.0f}
    );
}

void TargetManager::Clear() noexcept {
    _shadowCascadeViews.clear();
    _shadowCascadeViewsPrev.clear();
    _shadowAtlasView = {};
    Reflect::ForEachField(_graph, [&](auto& target) { target.Destroy(_allocator); });
    _shadowMapPrev.Destroy(_allocator);
}

void TargetManager::NameGraphTargets() const noexcept {
    Reflect::ForEachField(_graph, [&](const auto& rt) {
        using Resource = typename std::remove_cvref_t<decltype(rt)>::TagType;
        if (rt.Valid())
            Vk::Debug::SetImageName(_ctx, rt.image.Handle(), Resource::name.string_view());
    });
}

} // namespace ZHLN::Renderer
