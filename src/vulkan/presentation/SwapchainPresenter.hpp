// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "vulkan/VulkanHeader.hpp"

#include "vulkan/FormatTags.hpp" // Format::R8G8B8A8_SRGB, the headless target format
#include "vulkan/presentation/PresentPacer.hpp"
#include "vulkan/PresentationOutcome.hpp"
#include <Zahlen/Render/PresentTiming.hpp>
#include <Zahlen/Error.hpp>
#include <cstdint>
#include <optional>
#include <span>
#include "vulkan/presentation/Surface.hpp"
#include "vulkan/presentation/Swapchain.hpp"
#include "vulkan/execution/CommandPool.hpp"
#include "vulkan/execution/CommandRecorder.hpp"
#include "vulkan/execution/FrameSync.hpp"
#include "vulkan/execution/RenderQueue.hpp"
#include "vulkan/memory/Allocator.hpp"
#include "vulkan/memory/ImageSlice.hpp"
#include "vulkan/memory/RenderTarget.hpp"
#include "vulkan/core/FrameConfig.hpp"
#include "vulkan/execution/SemaphorePool.hpp"

namespace ZHLN::Vk {

enum class PresentationError : uint8_t {
    ContextInvalid                ZHLN_ANNOTATION(ZHLN::Description<"Presentation context is missing a device or allocator"> {}) = 1,
    SwapchainCreationFailed       ZHLN_ANNOTATION(ZHLN::Description<"Swapchain creation failed"> {}),
    NativeSwapchainRequired       ZHLN_ANNOTATION(ZHLN::Description<"Native swapchain presentation is required"> {}),
    PrimaryWindowAlreadyPresented ZHLN_ANNOTATION(ZHLN::Description<"Primary window already has a swapchain"> {}),
    WindowNotPresented            ZHLN_ANNOTATION(ZHLN::Description<"No viewport for this window"> {}),
    SyncCreationFailed            ZHLN_ANNOTATION(ZHLN::Description<"Frame sync or command pool creation failed"> {}),
    PresentFormatMismatch         ZHLN_ANNOTATION(ZHLN::Description<"Viewport present format does not match the primary swapchain"> {}),
    OffscreenTargetUnavailable    ZHLN_ANNOTATION(ZHLN::Description<"A headless destination has no offscreen color target to draw into"> {}),
    PresentFailed                 ZHLN_ANNOTATION(ZHLN::Description<"vkQueuePresentKHR failed"> {}),
    PresentTimingQueueFull        ZHLN_ANNOTATION(ZHLN::Description<"The present timing queue is full, so timing info was not recorded (VK_ERROR_PRESENT_TIMING_QUEUE_FULL_EXT)"> {}),
    // vkQueuePresentKHR reports loss as well, and RenderPresentation asks:
    // a lost device has to stop the window loop rather than read as a
    // per-window present failure.
    DeviceLost ZHLN_ANNOTATION(ZHLN::Description<"The graphics device was lost (VK_ERROR_DEVICE_LOST)"> {}),
};

struct SwapchainTarget {
    ImageSlice image;
    uint32_t   imageIndex  = 0;
    uint32_t   slot        = 0;
    uint64_t   generation  = 1;
    bool       presentable = false;
};

// The offscreen presentation target format, stated once as a tag: the VkFormat
// below and the aspect that target views address both come from it, so the target
// that gets created and the blit that fills it cannot disagree.
using HeadlessColorTag                         = Format::R8G8B8A8_SRGB;
inline constexpr VkFormat kHeadlessColorFormat = HeadlessColorTag::vk;

class SwapchainPresenter {
  public:
    SwapchainPresenter() noexcept = default;
    ~SwapchainPresenter() noexcept;

    SwapchainPresenter(const SwapchainPresenter&)                    = delete;
    auto operator=(const SwapchainPresenter&) -> SwapchainPresenter& = delete;
    SwapchainPresenter(SwapchainPresenter&&) noexcept                = default;
    auto operator=(SwapchainPresenter&&) noexcept -> SwapchainPresenter&;

    Surface       surface;
    Swapchain     swapchain;
    SemaphorePool presentSemaphores;

    // Offscreen color is the presentation output when no swapchain exists.
    RenderTarget<HeadlessColorTag> headlessColorTarget;

    FrameSync<kFramesInFlight>                         sync;
    CommandPools<kFramesInFlight, QueueType::Graphics> pools;

    uint32_t frameIndex = 0;

    uint64_t resourceGeneration = 1;

    [[nodiscard]] auto Init(const Context& ctx, Allocator& alloc, uint32_t width, uint32_t height, uint32_t graphicsFamily, bool vsync = true)
        -> std::expected<void, ErrorCode>;

    [[nodiscard]] auto Rebuild(uint32_t width, uint32_t height) -> std::expected<void, ErrorCode>;

    void Cleanup() noexcept;

    [[nodiscard]] auto AcquireNext(VkExtent2D desiredExtent, bool allowRebuild) noexcept -> PresentationOutcome<SwapchainTarget>;

    void PreparePresent(CommandRecorder& recorder, uint32_t imageIndex, VkImageLayout currentLayout) const noexcept;

    [[nodiscard]] auto Present(
        VkQueue                          graphicsQueue,
        VkQueue                          presentQueue,
        ExecutableCommands               cmds,
        uint32_t                         imageIndex,
        std::span<const SemaphoreSubmit> extraWaits = {}
    ) noexcept -> PresentationOutcome<PresentSuboptimal>;

    void AdvanceFrame() noexcept {
        frameIndex = NextFrameSlot(frameIndex);
    }

    [[nodiscard]] auto GetPresentFormat() const noexcept -> VkFormat {
        return swapchain.Valid() ? swapchain.Get().format : kHeadlessColorFormat;
    }

    [[nodiscard]] auto HasSwapchain() const noexcept -> bool {
        return swapchain.Valid();
    }
    [[nodiscard]] auto HasSurface() const noexcept -> bool {
        return surface.Get() != VK_NULL_HANDLE;
    }
    [[nodiscard]] auto Extent() const noexcept -> VkExtent2D {
        return swapchain.Valid() ? swapchain.Get().extent : headlessColorTarget.extent;
    }
    [[nodiscard]] auto SlotCommand(uint32_t slot) const noexcept -> VkCommandBuffer {
        return pools.Cmd(slot);
    }

    [[nodiscard]] auto PresentSemaphore(uint32_t imageIndex) const noexcept -> VkSemaphore {
        return swapchain.Valid() ? presentSemaphores[imageIndex] : VK_NULL_HANDLE;
    }

    [[nodiscard]] auto GetPresentTiming() const noexcept -> PresentTimingMetrics {
        return _pacer.Metrics();
    }
    [[nodiscard]] auto GetPacedDeltaTime() const noexcept -> std::optional<float> {
        return _pacer.PacedDeltaSeconds();
    }

  private:
    const Context* _ctx   = nullptr;
    Allocator*     _alloc = nullptr;
    bool           _vsync = true;
    PresentPacer   _pacer;
};

} // namespace ZHLN::Vk
