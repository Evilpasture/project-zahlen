// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Presentation/Target.hpp"
#include "Render/DeviceLoss.hpp"
#include "Render/FrameExecution.hpp"
#include "Render/PresentationState.hpp"
#include "Render/ResourceStore.hpp"
#include <Core/EngineLog.hpp>
#include <Core/ErrorCode.hpp>
#include <array>
#include <cstdint>
#include <span>
#include <utility>

namespace ZHLN::Renderer {

auto PresentationState::ReconcileDestination(FrameDestinations::Window& dest, VkCommandBuffer cmd) noexcept
    -> std::expected<Vk::AttachmentLayout, ErrorCode> {
    if (!dest.acquired) {
        return std::unexpected(DestinationError::ExpiredFrameTarget);
    }
    auto& image = *dest.acquired;
    if (image.drawn) {
        return image.layout;
    }

    image.image.DiscardTo<VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL>(cmd);
    Vk::DynamicPass(image.image.Extent2D())
        .ClearColor(image.image.Assume<VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL>(), kClearColorScene)
        .Execute(cmd, [] {});
    image.layout = Vk::AttachmentLayout::ColorAttachment;

    if (device.ConsumeUnwrittenTargetWarning()) {
        Log(
            "Acquired window target (extent {}x{}) was not written this frame; presenting the background instead.",
            image.image.extent.width, image.image.extent.height
        );
    }
    return image.layout;
}


auto PresentationState::PresentUsedWindows(GeometryManager& geometry, bool computeSubmitted) noexcept -> PresentBatch {
    PresentBatch presented;

    // One window, one entry: a window that cannot present does not take the others
    // with it -- every failure goes in the batch.
    for (auto& dest: destinations.Windows()) {
        if (!dest.acquired) {
            continue;
        }
        const uint64_t          windowId      = dest.id;
        Vk::SwapchainPresenter& destPresenter = dest.Presenter();
        auto                    recording     = destinations.FindRecording(windowId);
        if (!recording || !recording->IsRecording()) {
            Log("Window target has no command stream to present.");
            dest.acquired.reset();
            destPresenter.AdvanceFrame();
            presented.EmplaceSuccess(PresentOutcome {.windowId = windowId, .disposition = PresentDisposition::NotRecorded});
            continue;
        }
        geometry.RecordPendingUpdates(recording->Handle());
        const auto reconciled = ReconcileDestination(dest, recording->Handle());
        if (!reconciled) {
            kLog.Error("Window target cannot be presented: {}.", reconciled.error());
            dest.acquired.reset();
            destPresenter.AdvanceFrame();
            presented.EmplaceSuccess(PresentOutcome {.windowId = windowId, .disposition = PresentDisposition::NotReconcilable});
            continue;
        }

        std::array<Vk::SemaphoreSubmit, 4> waits {};
        uint32_t waitCount = 0;
        const uint64_t stagingValue = device.transferRingBuffer.GetCurrentValue();
        if (device.transferRingBuffer.GetSemaphore() != VK_NULL_HANDLE && stagingValue > 0) {
            waits[waitCount++] = Vk::SemaphoreSubmit::Timeline(device.transferRingBuffer.GetSemaphore(), stagingValue, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT);
        }

        // Overlap CPU frame N with GPU frame N-1: order behind the previous slot's
        // graphics timeline instead of stalling the CPU in BeginFrame.
        if (auto prevGfxDep = destPresenter.sync.GetGraphicsWaitDependency(
                Vk::PreviousFrameSlot(destPresenter.frameIndex), VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT
            )) {
            waits[waitCount++] = *prevGfxDep;
        }

        if (computeSubmitted) {
            if (auto dep = presenter.sync.GetComputeWaitDependency(presenter.frameIndex, Vk::kAsyncComputeConsumerStages)) {
                waits[waitCount++] = *dep;
            }
        }

        const VkImageLayout currentLayout = Vk::ToVkImageLayout(*reconciled);
        destPresenter.PreparePresent(recording->Handle(), dest.acquired->imageIndex, currentLayout);
        auto executable = std::move(*recording).End();
        if (!executable) {
            const bool lost = IsDeviceLost(executable.error());
            presented.EmplaceError(PresentFailure {.windowId = windowId, .error = AsFrameError(executable.error())});
            dest.acquired.reset();
            destPresenter.AdvanceFrame();
            if (lost) {
                break;
            }
            continue;
        }
        auto result = destPresenter.Present(
            device.ctx.GraphicsQueue(), device.ctx.PresentQueue(), std::move(*executable), dest.acquired->imageIndex,
            std::span<const Vk::SemaphoreSubmit> {waits.data(), waitCount}
        );
        if (!result) {
            const bool lost = IsDeviceLost(result.error());
            kLog.Error("Present for window {:p} failed ({}); presenting other windows.", static_cast<const void*>(dest.target), result.error());
            presented.EmplaceError(PresentFailure {.windowId = windowId, .error = AsFrameError(result.error())});
            dest.acquired.reset();
            destPresenter.AdvanceFrame();
            if (lost) {
                break;
            }
            continue;
        }

        // An engaged optional means "presented, but rebuild the swapchain".
        const bool suboptimal = result->has_value();
        if (suboptimal) {
            const Extent2D size = dest.target != nullptr ? dest.target->GetFramebufferExtent() : Extent2D {};
            if (size.width != 0 && size.height != 0) {
                if (!destPresenter.Rebuild(size.width, size.height)) {
                    kLog.Warn("Window rebuild after present failed; retrying next frame.");
                }
            }

            dest.acquired.reset();
            dest.cachedGeneration = destPresenter.resourceGeneration;
        }

        presented.EmplaceSuccess(
            PresentOutcome {.windowId = windowId, .disposition = suboptimal ? PresentDisposition::Suboptimal : PresentDisposition::Presented}
        );
        destPresenter.AdvanceFrame();
    }

    return presented;
}

} // namespace ZHLN::Renderer
