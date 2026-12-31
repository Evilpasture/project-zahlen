// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Render/FrameDestinations.hpp"
#include "Render/Renderer.hpp"
#include "Render/Outcome.hpp"
#include "Render/TargetManager.hpp"
#include "Vulkan/Presentation/SwapchainPresenter.hpp"
#include "Vulkan/Rendering.hpp"
#include <Core/ErrorCode.hpp>
#include <Zahlen/GUI/Data.hpp>
#include <Zahlen/Render/Info.hpp>
#include <Zahlen/Render/DeviceLostPolicy.hpp>
#include <Zahlen/Render/Vertex.hpp>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <vector>

namespace ZHLN {
class PresentationTarget;
} // namespace ZHLN

namespace ZHLN::Renderer {

class GeometryManager;
class SceneBindings;
struct ResourceStore;
class FrameExecution;
struct FrameAddressBlock;

/// Internal stand-in for the public FrameTarget capability. PresentationState
/// stamps and checks target identity in these terms; Context -- the one
/// friend FrameTarget names -- mints and unpacks the public type at its own
/// boundary, so no public header has to know this type exists.
struct TargetKey {
    uint64_t  renderer    = 0;
    uint64_t  frame       = 0;
    uint64_t  window      = 0;
    uint64_t  acquisition = 0;
    TextureID texture     {};
    bool      valid       = false;

    [[nodiscard]] static constexpr auto For(
        uint64_t rendererId, uint64_t frameSerial, uint64_t windowId, uint64_t acquisitionSerial
    ) noexcept -> TargetKey {
        return TargetKey {
            .renderer    = rendererId,
            .frame       = frameSerial,
            .window      = windowId,
            .acquisition = acquisitionSerial,
            .valid       = rendererId != 0 && frameSerial != 0 && windowId != 0 && acquisitionSerial != 0,
        };
    }
};

/// Where frames end up: the presentation target the engine handed over, the
/// primary swapchain presenter and the per-window destinations it vendored,
/// the primary depth target, the current scene target, the UI submitted for
/// the frame, the viewport the host asked for, and the serials that stamp
/// every FrameTarget. Frame open/closed and the frame serial itself live in
/// FrameExecution and are passed to the calls that stamp or check targets.
struct PresentationState {
    Device&          device;
    Vk::HeapManager& heaps;
    PresentationTarget&   presentationTarget;

    Vk::SwapchainPresenter presenter;
    // Primary scene depth is a presentation resource: it is recreated with
    // the swapchain and bound into the decal heap slot from here.
    Vk::RenderTarget<Vk::Format::D32_SFloat_S8_UInt> primaryDepthTarget;
    FrameDestinations                                destinations;
    PresentationMode                                 presentationMode = PresentationMode::NativeSwapchain;

    struct UISubmission {
        WindowID                    window;
        std::vector<UIBatch>        batches;
        std::vector<VertexPosition> positions;
        std::vector<VertexSurface>  surfaces;
    };
    std::vector<UISubmission> submittedUI;

    static inline std::atomic<uint64_t> nextRendererId {1};
    uint64_t                            rendererId      = nextRendererId.fetch_add(1, std::memory_order::relaxed);
    uint64_t                            nextAcquisition = 1;

    std::optional<Vk::ImageSlice> sceneTarget;

    PresentationState(PresentationTarget& target, Device& deviceRef, Vk::HeapManager& heapsRef) noexcept:
        device(deviceRef), heaps(heapsRef), presentationTarget(target) {
    }

    struct DestinationVend {
        FrameDestinations::Window* entry   = nullptr;
        bool                       created = false;
    };

    struct ResolvedTarget {
        FrameDestinations::Window& window;
        FrameDestinations::Recording& recorder;
        Vk::ImageSlice             image;
        Vk::AttachmentLayout&      layout;
        bool&                      drawn;
    };

    [[nodiscard]] auto FindOrCreateDestination(const PresentationTarget& aux, bool primary) noexcept -> std::expected<DestinationVend, ErrorCode>;
    [[nodiscard]] auto EnsureDepthTarget(FrameDestinations::Window& destination, SceneBindings& bindings) noexcept -> std::expected<void, ErrorCode>;
    [[nodiscard]] auto AcquireTarget(
        const PresentationTarget& aux, SceneBindings& bindings, bool frameOpen, uint64_t frameSerial, const FrameAddressBlock& addresses
    ) noexcept -> FrameOutcome<TargetKey>;
    [[nodiscard]] auto TargetAttachment(const PresentationTarget& aux, bool frameOpen, uint64_t frameSerial) const noexcept -> std::optional<TargetKey>;
    [[nodiscard]] auto ResolveTarget(
        const TargetKey& target, bool frameOpen, uint64_t frameSerial, ResourceStore& resources
    ) noexcept -> std::expected<ResolvedTarget, ErrorCode>;
    [[nodiscard]] auto FrameCommand() const noexcept -> VkCommandBuffer;
    [[nodiscard]] auto ReleaseTarget(const PresentationTarget& aux, std::atomic<bool>& deviceLost, DeviceLostPolicy deviceLostPolicy) noexcept
        -> std::expected<void, ErrorCode>;
    void               DestroyDestinations(bool drainDevice) noexcept;

    [[nodiscard]] auto ReconcileDestination(FrameDestinations::Window& dest, VkCommandBuffer cmd) noexcept
        -> std::expected<Vk::AttachmentLayout, ErrorCode>;
    [[nodiscard]] auto PresentUsedWindows(GeometryManager& geometry, bool computeSubmitted) noexcept -> PresentBatch;

    // The host-selected viewport override. One writer (SetViewport, from
    // Context::SetViewport and device-loss capture/adopt); readers go through
    // Viewport()/CustomViewport()/ClampedViewport() so a partial override can
    // never be assembled field-by-field mid-frame.
    void SetViewport(const ViewportRect& rect) noexcept {
        _viewportX = rect.x;
        _viewportY = rect.y;
        _viewportW = rect.width;
        _viewportH = rect.height;
    }

    [[nodiscard]] auto Viewport() const noexcept -> ViewportRect {
        return {.x = _viewportX, .y = _viewportY, .width = _viewportW, .height = _viewportH};
    }

    // The override as a value, empty when no override was ever set (both
    // dimensions zero) -- the shape device-loss capture/restore round-trips.
    [[nodiscard]] auto CustomViewport() const noexcept -> std::optional<ViewportRect> {
        if (_viewportW == 0U && _viewportH == 0U) {
            return std::nullopt;
        }
        return Viewport();
    }

    // The override clamped into a framebuffer extent; a degenerate override
    // (either dimension <= 1) means "the whole framebuffer".
    [[nodiscard]] auto ClampedViewport(const Extent2D& fb) const noexcept -> ViewportRect {
        if (_viewportW <= 1U || _viewportH <= 1U) {
            return {.x = 0, .y = 0, .width = fb.width, .height = fb.height};
        }
        const uint32_t x = std::min(_viewportX, fb.width);
        const uint32_t y = std::min(_viewportY, fb.height);
        return {.x = x, .y = y, .width = std::min(_viewportW, fb.width - x), .height = std::min(_viewportH, fb.height - y)};
    }

    [[nodiscard]] constexpr auto EffectiveViewport(const TargetManager& targets) const noexcept -> VkViewport {
        const auto& fb = targets.Graph().sceneColor.Extent();
        if (_viewportW <= 1 || _viewportH <= 1) {
            return VkViewport {
                .x        = 0.0F,
                .y        = 0.0F,
                .width    = static_cast<float>(fb.width),
                .height   = static_cast<float>(fb.height),
                .minDepth = 0.0F,
                .maxDepth = 1.0F,
            };
        }
        const uint32_t x = std::min<uint32_t>(_viewportX, fb.width);
        const uint32_t y = std::min<uint32_t>(_viewportY, fb.height);
        const uint32_t w = std::min<uint32_t>(_viewportW, fb.width - x);
        const uint32_t h = std::min<uint32_t>(_viewportH, fb.height - y);
        return VkViewport {
            .x        = static_cast<float>(x),
            .y        = static_cast<float>(y),
            .width    = static_cast<float>(w),
            .height   = static_cast<float>(h),
            .minDepth = 0.0F,
            .maxDepth = 1.0F,
        };
    }

    [[nodiscard]] auto ActivePresentation() noexcept -> Vk::SwapchainPresenter& {
        if (const auto active = destinations.Active()) {
            return active->Presenter();
        }
        return presenter;
    }

    [[nodiscard]] auto ActiveDepthTarget() noexcept -> Vk::RenderTarget<Vk::Format::D32_SFloat_S8_UInt>& {
        if (auto active = destinations.Active(); active && !active->IsPrimary()) {
            return active->depthTarget;
        }
        return primaryDepthTarget;
    }

  private:
    uint32_t _viewportX = 0;
    uint32_t _viewportY = 0;
    uint32_t _viewportW = 0;
    uint32_t _viewportH = 0;
};

} // namespace ZHLN::Renderer
