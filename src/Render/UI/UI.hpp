// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Vulkan/Header.hpp"

#include "Vulkan/Memory/BufferSpan.hpp"
#include "Vulkan/Rendering.hpp"
#include "Vulkan/FormatTags.hpp"
#include <Core/Error.hpp>
#include <Render/Render.hpp>
#include <Zahlen/GUI/Data.hpp>
#include <array>
#include <cstdint>
#include <expected>
#include <tuple>
#include <type_traits>
#include <utility>

namespace ZHLN::Vk {
class CommandEncoder;
}

namespace ZHLN::Renderer {

struct Device;
class SceneBindings;
class TextureManager;

// The UI's supported target formats are types, so the list is a TypeList and
// joins the graph's own vocabulary. UIVariants derives the value-space pipelines
// from it; this declaration is the single source of truth for both.
using SupportedUITargetFormats = Vk::TypeList<
    Vk::Format::B8G8R8A8_SRGB, Vk::Format::B8G8R8A8_UNorm, Vk::Format::R8G8B8A8_SRGB, Vk::Format::R8G8B8A8_UNorm,
    Vk::Format::R16G16B16A16_SFloat>;

template <Vk::Format::IsFormat Format>
using UIColorPass = Vk::DynamicPass<1, false, Vk::AttachmentFormats<Vk::Format::Undefined, Format>>;

template <typename Formats>
struct UIVariants;

template <typename... Fs>
struct UIVariants<Vk::TypeList<Fs...>> {
    static_assert(sizeof...(Fs) > 0, "a UI target format list with no formats has no pipelines to build");

    // Both, cross-checked: the list is a colour-target list by construction, and
    // the tag says so itself. The graph's attachment classification stays keyed
    // on image layout -- that is what says how an image takes part in a pass --
    // and this assertion catches a declaration that disagrees with it, rather
    // than introducing a second place where "is this a colour target" is decided.
    static_assert((Vk::Format::ColorFormat<Fs> && ...), "a UI render target is a colour attachment; a depth-stencil tag here would never bind");

    std::tuple<Vk::TypedPipeline<1, false, Vk::AttachmentFormats<Vk::Format::Undefined, Fs>>...> pipelines;

    template <Vk::Format::IsFormat Format>
    [[nodiscard]] auto Get() noexcept -> auto& {
        return std::get<Vk::TypedPipeline<1, false, Vk::AttachmentFormats<Vk::Format::Undefined, Format>>>(pipelines);
    }

    [[nodiscard]] auto Supports(VkFormat format) const noexcept -> bool {
        return std::apply(
            [format](const auto&... pipeline) {
                return ((format == std::remove_cvref_t<decltype(pipeline)>::FormatSet::color_formats[0] && pipeline.Valid()) || ...);
            },
            pipelines
        );
    }
};

class UI {
  public:
    // The subsystems Init used to be handed are bound once, here: FeatureBank
    // owns this UI for the renderer's whole life, so the references it already
    // holds are the ones this class needs.
    UI(Device& deviceRef, Vk::HeapManager& heapsRef, SceneBindings& bindingsRef, TextureManager& textureManager) noexcept;
    ~UI();

    UI(UI&&) noexcept;
    auto operator=(UI&&) noexcept -> UI&;
    UI(const UI&)                    = delete;
    auto operator=(const UI&) -> UI& = delete;

    auto Init(VkFormat presentFormat) -> std::expected<void, ErrorCode>;
    void DestroyBuffers() noexcept;

    void BeginFrame() noexcept;

    [[nodiscard]] auto SupportsFormat(VkFormat colorFormat) const noexcept -> bool;

    template <Vk::Format::IsFormat Format>
    void Record(const UIColorPass<Format>& pass, Vk::CommandEncoder& encoder, uint32_t width, uint32_t height, uint32_t frameIndex,
                UIDrawData uiData) noexcept;

    void RecordFallback(Vk::CommandEncoder& encoder, uint32_t width, uint32_t height, uint32_t frameIndex, VkFormat colorFormat,
                        UIDrawData uiData) noexcept;

  private:
    template <typename DrawBatch>
    void RecordBatches(Vk::CommandEncoder& encoder, uint32_t width, uint32_t height, uint32_t frameIndex, UIDrawData uiData,
                       DrawBatch&& drawBatch) noexcept;

    TextureManager*                 _textureManager    = nullptr;
    Device*                         _device            = nullptr;
    Vk::HeapManager*                _heaps             = nullptr;
    SceneBindings*                  _bindings          = nullptr;
    UIVariants<SupportedUITargetFormats> _pipelines;
    VkFormat                        _fallbackFormat = VK_FORMAT_UNDEFINED;
    Vk::Pipeline                    _fallbackPipeline;
    Vk::HeapMappingTable            _mappings;

    // The vertex buffers carry their own addresses, so there is no second array to
    // keep in step with them.
    std::array<Vk::BufferSpan<void>, Vk::kFramesInFlight> _vbos {};  // frame-arena spans; Device owns the pages

    std::array<uint32_t, Vk::kFramesInFlight> _arenaOffset {};
    std::array<uint32_t, Vk::kFramesInFlight> _arenaFrame {};
    uint32_t                                  _frameEpoch  = 0;
    bool                                      _initialized = false;
};

}
