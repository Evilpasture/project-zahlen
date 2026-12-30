// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Vulkan/Header.hpp"

#include "Render/TargetTags.hpp"
#include "Vulkan/Rendering.hpp"
#include <Zahlen/Core/Array.hpp>
#include <Core/Error.hpp>
#include <cstdint>
#include <expected>
#include <utility>

namespace ZHLN::Renderer {

class TargetManager {
  public:
    struct GraphResources {
        Vk::RenderTarget<Res_SceneColor> sceneColor;
        Vk::RenderTarget<Res_Velocity> velocityBuffer;
        Vk::RenderTarget<Res_NormRough> normalRoughnessBuffer;
        Vk::RenderTarget<Res_BakedMask> bakedMask;
        Vk::RenderTarget<Res_Lighting> lightingTarget;
        Vk::RenderTarget<Res_HdrSceneColor> hdrSceneColor;
        Vk::RenderTarget<Res_RcgiProbes> rcgiProbes;
        Vk::RenderTarget<Res_RcgiCascadeA> rcgiCascadeA;
        Vk::RenderTarget<Res_RcgiCascadeB> rcgiCascadeB;
        Vk::RenderTarget<Res_LightingGI> lightingGI;
        Vk::RenderTarget<Res_LightingAo> lightingAo;
        Vk::RenderTarget<Res_Ao> ao;
        Vk::RenderTarget<Res_SunShadowMask> sunShadowMask;
        Vk::RenderTarget<Res_SunShadowMaskScratch> sunShadowMaskScratch;
        Vk::RenderTarget<Res_BloomThresh> bloomThresholdTarget;
        Vk::RenderTarget<Res_BloomDown1> bloomDown1;
        Vk::RenderTarget<Res_BloomDown2> bloomDown2;
        Vk::RenderTarget<Res_BloomDown3> bloomDown3;
        Vk::RenderTarget<Res_BloomUp2> bloomUp2;
        Vk::RenderTarget<Res_BloomUp1> bloomUp1;
        Vk::RenderTarget<Res_BloomFinal> bloomFinalTarget;
        Vk::RenderTarget<Res_SmaaEdge> smaaEdgeTarget;
        Vk::RenderTarget<Res_SmaaWeight> smaaWeightTarget;
        Vk::RenderTarget<Res_ShadowMap> shadowMap;
        Vk::RenderTarget<Res_ShadowAtlas> shadowAtlas;
        Vk::RenderTarget<Res_VoxelMedia> voxelMedia;
        Vk::RenderTarget<Res_VoxelLight> voxelLight;
        Vk::RenderTarget<Res_VoxelInt> voxelIntegrated;
        Vk::RenderTarget<Res_TransNorm> transNormalBuffer;
        Vk::RenderTarget<Res_TransAnisotropy> transAnisotropyBuffer;
        Vk::RenderTarget<Res_TransSheen> transSheenBuffer;
        Vk::RenderTarget<Res_TransDepth> transDepthBuffer;

        Vk::RenderTarget<Res_TransLighting> transLightingTarget;
        Vk::RenderTarget<Res_HiZ> hizMap;
        Vk::RenderTarget<Res_AoDepth> aoDepth;
    };
    static constexpr uint32_t kShadowResolution = 2048;
    static constexpr uint32_t kCascades         = 4;

    static constexpr uint32_t kShadowAtlasSize = 4096;

    TargetManager(auto& ctx, auto& allocator, auto& ring) noexcept: _ctx(ctx), _allocator(allocator), _ring(ring) {
    }
    ~TargetManager() {
        Clear();
    }

    TargetManager(const TargetManager&)                        = delete;
    auto operator=(const TargetManager&) -> TargetManager&     = delete;
    TargetManager(TargetManager&&) noexcept                    = delete;
    auto operator=(TargetManager&&) noexcept -> TargetManager& = delete;

    [[nodiscard]] auto Recreate(VkExtent2D ext, VkExtent3D voxelExtent) -> std::expected<void, ErrorCode>;

    [[nodiscard]] auto InitShadows() -> std::expected<void, ErrorCode>;

    [[nodiscard]] auto ResizeShadows(uint32_t resolution) noexcept -> std::expected<void, ErrorCode>;

    void RecordInitialLayouts(VkCommandBuffer cmd) const noexcept;

    void NameGraphTargets() const noexcept;

    void Clear() noexcept;

    [[nodiscard]] auto Graph() noexcept -> GraphResources& {
        return _graph;
    }
    [[nodiscard]] auto Graph() const noexcept -> const GraphResources& {
        return _graph;
    }

    [[nodiscard]] auto ShadowMapPrev() noexcept -> Vk::RenderTarget<Res_ShadowMap>& {
        return _shadowMapPrev;
    }
    [[nodiscard]] auto ShadowMapPrev() const noexcept -> const Vk::RenderTarget<Res_ShadowMap>& {
        return _shadowMapPrev;
    }

    [[nodiscard]] auto CascadeViews() const noexcept -> std::span<const Vk::AttachmentView> {
        return _shadowCascadeViews;
    }
    [[nodiscard]] auto CascadeViewsPrev() const noexcept -> std::span<const Vk::AttachmentView> {
        return _shadowCascadeViewsPrev;
    }
    void SwapCascadeViews() noexcept {
        std::swap(_shadowCascadeViews, _shadowCascadeViewsPrev);
    }

    [[nodiscard]] auto AtlasView() noexcept -> Vk::AttachmentView& {
        return _shadowAtlasView;
    }
    [[nodiscard]] auto AtlasView() const noexcept -> const Vk::AttachmentView& {
        return _shadowAtlasView;
    }

  private:
    // One attachment view per shadow cascade layer, created through the
    // target's forwarding CreateAttachmentView (the target owns the image).
    template <typename TargetT>
    [[nodiscard]] auto CreateCascadeViews(VkDevice device, const TargetT& target) const -> std::expected<ZHLN::Array<Vk::AttachmentView>, ErrorCode> {
        ZHLN::Array<Vk::AttachmentView> out;
        out.resize(kCascades);
        for (uint32_t i = 0; i < kCascades; ++i) {
            auto view_res = target.CreateAttachmentView(device, VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, i, 1, VK_IMAGE_VIEW_TYPE_2D_ARRAY);
            if (!view_res) {
                return std::unexpected(view_res.error());
            }
            out[i] = std::move(*view_res);
        }
        return out;
    }

    Vk::Context&                                 _ctx;
    Vk::Allocator&                               _allocator;
    Vk::CommandRing<Vk::QueueTags::Graphics, 8>& _ring;

    GraphResources _graph;

    Vk::RenderTarget<Res_ShadowMap> _shadowMapPrev;
    ZHLN::Array<Vk::AttachmentView>        _shadowCascadeViews;
    ZHLN::Array<Vk::AttachmentView>        _shadowCascadeViewsPrev;
    Vk::AttachmentView                     _shadowAtlasView;
};

// The two cascade images are swapped each frame. Keep their C++ types equal,
// even though one is graph-bound and the other is retained for the next frame.
static_assert(std::is_same_v<
    decltype(std::declval<TargetManager::GraphResources&>().shadowMap),
    std::remove_reference_t<decltype(std::declval<TargetManager&>().ShadowMapPrev())>>);

} // namespace ZHLN::Renderer
