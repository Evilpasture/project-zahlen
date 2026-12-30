// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Vulkan/Header.hpp"

#include <Zahlen/Core/Defer.hpp>
#include <type_traits>

// Rendering.hpp includes this header before RenderGraph.hpp. Keep the pure
// graph tag in its own header so physical targets can depend on it without
// making compile-time graph analysis depend on GPU allocation code.
#include "Vulkan/Graph/Image.hpp"
#include "Vulkan/Memory/Allocator.hpp"
#include "Vulkan/Core/RenderCore.hpp"

namespace ZHLN::Vk {

// A physical image can be described by a format alone. Graph-specific
// allocation policy is opt-in through the tag, never required for raw targets.
//
// A tag names its format one of two ways, and both name the same fact: a graph
// resource tag carries the VkFormat it is allocated with (T::format, itself
// derived from the resource's own format tag), while a format tag carries T::vk.
// Reading either here lets a physical target be described by a resource tag
// or by a format tag with one trait.
template <typename T>
struct TargetTraits {
    static constexpr VkFormat format = [] {
        if constexpr (requires { T::vk; })
            return T::vk;
        else
            return T::format;
    }();
    static constexpr VkImageAspectFlags aspect = [] {
        if constexpr (requires { T::aspect; })
            return T::aspect;
        else
            return GetFormatAspect(format);
    }();
    static constexpr std::string_view name = [] {
        if constexpr (requires { T::name.string_view(); })
            return T::name.string_view();
        else if constexpr (requires { T::name; })
            return std::string_view(T::name);
        else
            return std::string_view {};
    }();
    static constexpr uint32_t scale_divisor = [] {
        if constexpr (requires { T::scale_divisor; })
            return T::scale_divisor;
        else
            return 1u;
    }();
    static constexpr bool is_3d = [] {
        if constexpr (requires { T::is_3d; })
            return T::is_3d;
        else
            return false;
    }();
    static constexpr bool is_mipmapped = [] {
        if constexpr (requires { T::is_mipmapped; })
            return T::is_mipmapped;
        else
            return false;
    }();
    static constexpr bool is_persistent = [] {
        if constexpr (requires { T::is_persistent; })
            return T::is_persistent;
        else
            return false;
    }();
    static constexpr bool is_swapchain = [] {
        if constexpr (requires { T::is_swapchain; })
            return T::is_swapchain;
        else
            return false;
    }();
};

template <typename Tag>
class RenderTarget {
  public:
    // The type-level surface: graph code reads TagType/format/aspect and the
    // traits off the target type itself. Only the data members below are
    // locked down.
    using TagType                                     = Tag;
    using Traits                                      = TargetTraits<Tag>;
    static constexpr std::string_view   name          = Traits::name;
    static constexpr VkFormat           format        = Traits::format;
    static constexpr VkImageAspectFlags aspect        = Traits::aspect;
    static constexpr bool               is_swapchain  = Traits::is_swapchain;
    static constexpr bool               is_persistent = Traits::is_persistent;
    static constexpr uint32_t           scale_divisor = Traits::scale_divisor;
    static constexpr bool               is_3d         = Traits::is_3d;
    static constexpr bool               is_mipmapped  = Traits::is_mipmapped;

    static_assert(scale_divisor > 0, "Render target scale divisor must be nonzero");
    static_assert(!is_3d || (!is_mipmapped && scale_divisor == 1), "3D targets do not use 2D mip/scaling policy");
    static_assert(!is_mipmapped || (aspect & VK_IMAGE_ASPECT_COLOR_BIT) != 0, "Mipmapped graph targets must be color images");

    // Keep extent's dimensional type: many callers pass a 2D extent directly
    // to DynamicPass, while voxel targets must retain their depth dimension.
    using ExtentType = std::conditional_t<is_3d, VkExtent3D, VkExtent2D>;

  private:
    // The fields stay private: Create/Destroy are the only mutators, so the
    // extent and mip count can never drift from the backing image. Callers
    // use the forwarding operations below (Handle/View/MipSlice/
    // CreateAttachmentView/GenerateMipmaps) instead of reaching the owned
    // subobjects -- and no observer is named after a member type, which
    // would change that type name's meaning in the complete class scope
    // ([basic.scope.class], GCC -Wchanges-meaning; the Extent alias is
    // ExtentType for the same reason).
    Image                       _image;
    AttachmentView              _attachmentView;
    std::vector<AttachmentView> _mipAttachmentViews;
    ExtentType                  _extent {};
    uint32_t                    _mipLevels = 1;

  public:

    RenderTarget()                                           = default;
    RenderTarget(const RenderTarget&)                        = delete;
    auto operator=(const RenderTarget&) -> RenderTarget&     = delete;
    RenderTarget(RenderTarget&&) noexcept                    = default;
    auto operator=(RenderTarget&&) noexcept -> RenderTarget& = default;
    ~RenderTarget()                                          = default;

    [[nodiscard]] auto Extent() const noexcept -> const ExtentType& {
        return _extent;
    }
    [[nodiscard]] auto MipLevels() const noexcept -> uint32_t {
        return _mipLevels;
    }
    [[nodiscard]] auto Handle() const noexcept -> VkImage {
        return _image.Handle();
    }
    [[nodiscard]] auto View(
        VkImageAspectFlags viewAspect = aspect,
        uint32_t           baseMip    = 0,
        uint32_t           mipCount   = VK_REMAINING_MIP_LEVELS,
        uint32_t           baseLayer  = 0,
        uint32_t           layerCount = VK_REMAINING_ARRAY_LAYERS,
        VkImageViewType    viewType   = VK_IMAGE_VIEW_TYPE_MAX_ENUM
    ) const noexcept -> ImageView {
        return _image.View(viewAspect, baseMip, mipCount, baseLayer, layerCount, viewType);
    }
    [[nodiscard]] auto MipSlice(uint32_t level) const noexcept -> ImageSlice {
        return ImageSlice {_image.Handle(), _mipAttachmentViews[level], _extent, format, aspect};
    }
    [[nodiscard]] auto CreateAttachmentView(
        VkDevice           device,
        VkImageAspectFlags viewAspect = aspect,
        uint32_t           baseMip    = 0,
        uint32_t           mipCount   = VK_REMAINING_MIP_LEVELS,
        uint32_t           baseLayer  = 0,
        uint32_t           layerCount = VK_REMAINING_ARRAY_LAYERS,
        VkImageViewType    viewType   = VK_IMAGE_VIEW_TYPE_MAX_ENUM
    ) const -> std::expected<AttachmentView, ErrorCode> {
        return _image.CreateAttachmentView(device, viewAspect, baseMip, mipCount, baseLayer, layerCount, viewType);
    }
    // The mip-tail finishing step both copy/mip callers shared verbatim:
    // generate the chain when there is one, otherwise retire mip 0 to its
    // shader-read layout.
    void GenerateMipmaps(VkCommandBuffer cmd) const noexcept {
        if (_mipLevels > 1) {
            Vk::GenerateMipmaps(cmd, _image.Handle(), _extent.width, _extent.height);
        } else {
            View().Mip(0).template Transition<VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL>(cmd);
        }
    }
    [[nodiscard]] auto State() const noexcept -> TypedImage<VK_IMAGE_LAYOUT_UNDEFINED> {
        return AsSlice().template Assume<VK_IMAGE_LAYOUT_UNDEFINED>();
    }
    [[nodiscard]] auto AsSlice() const noexcept -> ImageSlice {
        return ImageSlice {_image.Handle(), _attachmentView, _extent, format, aspect};
    }

    template <VkImageLayout OldLayout, VkImageLayout NewLayout>
    void Transition(VkCommandBuffer cmd) const noexcept {
        View().template Transition<OldLayout, NewLayout>(cmd);
    }

    template <VkImageLayout TargetLayout>
    void DiscardTo(VkCommandBuffer cmd) const noexcept {
        View().template DiscardTo<TargetLayout>(cmd);
    }
    [[nodiscard]] auto Valid() const noexcept -> bool {
        return _image.Valid() && _attachmentView.Valid();
    }
    explicit operator bool() const noexcept {
        return Valid();
    }

    void Destroy(Allocator& allocator) noexcept {
        _mipAttachmentViews.clear();
        _attachmentView = {};
        allocator.DestroyImage(_image);
        _extent    = {};
        _mipLevels = 1;
    }

    // Explicit descriptor for physical allocations with non-DAG usage or
    // array-layer policies (e.g. headless color and shadow cascades).
    struct RenderTargetDescriptor {
        ImageUsage usage          = ImageUsage::None;
        uint32_t   arrayLayers    = 1;
        uint32_t   mipLevels      = 1;
        bool       cubeCompatible = false;
    };

    [[nodiscard]] static auto
        Create(Allocator& allocator, VkDevice device, VkExtent2D extent2D, RenderTargetDescriptor desc) -> std::expected<RenderTarget, ErrorCode>
        requires(!is_3d)
    {
        RenderTarget rt;
        rt._extent                  = extent2D;
        rt._mipLevels               = std::max(1u, desc.mipLevels);
        auto imageConfig           = ImageConfig::Texture2D(extent2D, format, desc.usage, rt._mipLevels, desc.arrayLayers);
        imageConfig.cubeCompatible = desc.cubeCompatible;
        return CreateFromConfig(allocator, device, std::move(rt), imageConfig);
    }

    // Graph-owned target. Extra usage is strictly additive; format-specific
    // features and exceptional fixed resolutions are chosen by TargetManager.
    [[nodiscard]] static auto
        Create(Allocator& allocator, VkDevice device, VkExtent2D fullExtent, VkExtent3D voxelExtent, ImageUsage extraUsage = ImageUsage::None)
            -> std::expected<RenderTarget, ErrorCode> {
        RenderTarget rt;
        if constexpr (is_3d) {
            rt._extent   = voxelExtent;
            auto config = ImageConfig::Texture3D(voxelExtent, format, ImageUsage::Storage | ImageUsage::Sampled | ImageUsage::TransferDst | extraUsage);
            return CreateFromConfig(allocator, device, std::move(rt), config);
        } else {
            rt._extent        = {std::max(1u, fullExtent.width / scale_divisor), std::max(1u, fullExtent.height / scale_divisor)};
            ImageUsage usage = ImageUsage::Sampled | extraUsage;
            if constexpr ((aspect & VK_IMAGE_ASPECT_DEPTH_BIT) != 0)
                usage |= ImageUsage::DepthStencilAttachment;
            else
                usage |= ImageUsage::ColorAttachment;
            if constexpr (scale_divisor > 1)
                usage |= ImageUsage::Storage;
            if constexpr (is_mipmapped) {
                rt._mipLevels = GetMipLevels(rt._extent.width, rt._extent.height);
                usage |= ImageUsage::TransferSrc | ImageUsage::TransferDst;
            }
            auto config = ImageConfig::Texture2D(rt._extent, format, usage, rt._mipLevels);
            return CreateFromConfig(allocator, device, std::move(rt), config);
        }
    }

  private:
    [[nodiscard]] static auto
        CreateFromConfig(Allocator& allocator, VkDevice device, RenderTarget rt, ImageConfig config) -> std::expected<RenderTarget, ErrorCode> {
        auto img = Vk::Image::Create(allocator, config);
        if (!img)
            return std::unexpected(img.error());
        rt._image = std::move(*img);
        ZHLN::defer cleanup([&] { rt.Destroy(allocator); });
        // The view preserves depth/stencil aspects and all image mip levels.
        auto view = rt._image.CreateAttachmentView(device, aspect);
        if (!view)
            return std::unexpected(view.error());
        rt._attachmentView = std::move(*view);
        if constexpr (is_mipmapped) {
            rt._mipAttachmentViews.reserve(rt._mipLevels);
            for (uint32_t m = 0; m < rt._mipLevels; ++m) {
                auto mipView = rt._image.CreateAttachmentView(device, aspect, m, 1);
                if (!mipView)
                    return std::unexpected(mipView.error());
                rt._mipAttachmentViews.push_back(std::move(*mipView));
            }
        }
        return std::move(rt);
    }
};

static_assert(!std::is_aggregate_v<RenderTarget<Format::D32_SFloat_S8_UInt>>, "RenderTarget carries invariants; it is not a data bag.");

template <VkImageLayout TargetLayout, typename GraphTag>
[[nodiscard]] constexpr auto Transition(VkCommandBuffer cmd, const RenderTarget<GraphTag>& rt, Tag<TargetLayout>) noexcept;

template <VkImageLayout L, typename Tag>
Vk::TypedImage<L> AssumeLayout(const Vk::RenderTarget<Tag>& rt, VkImageAspectFlags aspect = RenderTarget<Tag>::aspect) {
    return rt.AsSlice().template Assume<L>(aspect);
}

template <typename Usage>
    requires requires { typename Usage::Resource; }
struct UsageLayout {
    static_assert(requires { typename Usage::Resource; }, "UsageLayout requires a valid Vk::Usage type.");

    static constexpr VkImageLayout      layout = Usage::layout;
    static constexpr VkImageAspectFlags aspect = Usage::Resource::aspect;
};

template <typename Usage, typename T>
[[nodiscard]] constexpr auto Assume(const T& resource) noexcept {
    using Layout = UsageLayout<Usage>;
    return AssumeLayout<Layout::layout>(resource, Layout::aspect);
}

template <VkImageLayout TargetLayout, typename T>
constexpr auto TransitionSingle(VkCommandBuffer cmd, const T& res) noexcept {
    return std::get<0>(TransitionBatch<TargetLayout>(cmd, res));
}

template <VkImageLayout TargetLayout, typename... Resources>
[[nodiscard]] constexpr auto TransitionBatch(VkCommandBuffer cmd, const Resources&... resources) noexcept;

template <VkImageLayout L, typename Tuple>
[[nodiscard]] auto TransitionAllTo(VkCommandBuffer cmd, const Tuple& atts) {
    return std::apply([&](const auto&... a) { return Vk::TransitionBatch<L>(cmd, a...); }, atts);
}

template <typename... Targets>
struct RenderTargetBundle {
    std::tuple<Targets&...> targets;

    constexpr explicit RenderTargetBundle(Targets&... t) noexcept: targets(t...) {
    }

    [[nodiscard]] auto Recreate(Allocator& alloc, VkDevice device, VkExtent2D extent) -> std::expected<void, ErrorCode> {
        std::expected<void, ErrorCode> result;
        std::apply(
            [&](auto&... t) {
                (
                    [&] {
                        if (!result)
                            return;
                        auto created = std::remove_cvref_t<decltype(t)>::Create(
                            alloc, device, extent, typename std::remove_cvref_t<decltype(t)>::RenderTargetDescriptor {}
                        );
                        if (!created) {
                            result = std::unexpected(created.error());
                            return;
                        }
                        t.Destroy(alloc);
                        t = std::move(*created);
                    }(),
                    ...);
            },
            targets
        );
        return result;
    }

    template <VkImageLayout TargetLayout>
    [[nodiscard]] constexpr auto Transition(VkCommandBuffer cmd) const noexcept {
        return std::apply([&](const auto&... t) { return TransitionBatch<TargetLayout>(cmd, t...); }, targets);
    }
};

template <typename... Ts>
[[nodiscard]] constexpr auto TieTargets(Ts&... tgts) noexcept {
    return RenderTargetBundle<Ts...>(tgts...);
}

template <typename... Images>
[[nodiscard]] auto ClearAndPrepareGroup(VkCommandBuffer cmd, VkExtent2D extent, Color4 clear, Images&... imgs) {
    auto bundle = Vk::TieTargets(imgs...);
    auto atts   = bundle.template Transition<VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL>(cmd);
    Vk::DynamicPass(extent).AddColorGroup(atts, ColorOp::Clear(clear)).Execute(cmd, []() {});
    return TransitionAllTo<VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL>(cmd, atts);
}

} // namespace ZHLN::Vk

#include "Vulkan/Memory/RenderTarget.inl"
#include <Core/ErrorCode.hpp>
