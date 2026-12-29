// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Presentation/Target.hpp"
#include "Render/DeviceLoss.hpp"
#include "Render/FrameExecution.hpp"
#include "Render/PresentationState.hpp"
#include "Render/PresentationSurface.hpp"
#include "Render/ResourceStore.hpp"
#include "Render/SceneBindings.hpp"
#include <Core/EngineLog.hpp>
#include <Core/ErrorCode.hpp>
#include <memory>
#include <utility>
#include <Render/Outcome.hpp>

namespace ZHLN::Renderer {

namespace {

[[nodiscard]] auto AcquireDestinationImage(
    FrameDestinations& destinations, uint64_t& nextAcquisitionSerial, FrameDestinations::Window& dest
) noexcept
    -> std::expected<ZHLN::Optional<FrameDestinations::Acquired&>, ErrorCode> {
    if (dest.acquired.has_value()) {
        return *dest.acquired;
    }

    if (dest.target == nullptr) {
        return std::nullopt;
    }

    Vk::SwapchainPresenter& destPresenter = dest.Presenter();
    const Extent2D          size          = dest.target->GetFramebufferExtent();
    auto                    acquired      = destPresenter.AcquireNext(VkExtent2D {.width = size.width, .height = size.height}, !dest.IsPrimary());

    if (!acquired) {
        destinations.AbortRecording(dest.id);
        dest.cachedGeneration = destPresenter.resourceGeneration;
        return std::unexpected(AsFrameError(acquired.error()));
    }

    if (!acquired->has_value()) {
        destinations.AbortRecording(dest.id);
        dest.cachedGeneration = destPresenter.resourceGeneration;
        return std::nullopt;
    }

    const Vk::SwapchainTarget& image = **acquired;
    if (dest.cachedGeneration != 0 && dest.cachedGeneration != image.generation) {
        kLog.Debug("Window presentation resources rebuilt (generation {} -> {}).", dest.cachedGeneration, image.generation);
    }
    dest.cachedGeneration = image.generation;

    return dest.acquired.emplace(
        FrameDestinations::Acquired {
            .image      = image.image,
            .imageIndex = image.imageIndex,
            .serial     = nextAcquisitionSerial++,
        }
    );
}

} // namespace

auto PresentationState::EnsureDepthTarget(FrameDestinations::Window& destination, SceneBindings& bindings) noexcept -> std::expected<void, ErrorCode> {
    const VkExtent2D extent = destination.Presenter().Extent();
    if (extent.width == 0 || extent.height == 0) {
        return std::unexpected(DestinationError::SurfaceUnusable);
    }

    auto& target = destination.IsPrimary() ? primaryDepthTarget : destination.depthTarget;
    if (target.Valid() && target.extent.width == extent.width && target.extent.height == extent.height) {
        return {};
    }

    auto created = Vk::RenderTarget<Vk::Format::D32_SFloat_S8_UInt>::Create(
        device.allocator, device.ctx.Device(), extent, {.usage = Vk::ImageUsage::DepthStencilAttachment | Vk::ImageUsage::Sampled}
    );
    if (!created) {
        return std::unexpected(created.error());
    }

    target.Destroy(device.allocator);
    target = std::move(*created);

    if (destination.IsPrimary()) {
        if (auto immediate = Vk::ExecuteImmediate(
                device.graphicsCmdRing, [&](VkCommandBuffer cmd) {
                    target.DiscardTo<VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL>(cmd);
                    target.Transition<VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL>(cmd);
                }
            );
            !immediate) {
            target.Destroy(device.allocator);
            return std::unexpected(immediate.error());
        }
        if (bindings.decalDepthSlot.Valid()) {
            bindings.heapManager.BindImage(bindings.decalDepthSlot, target.image.View(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        }
        Vk::Debug::SetImageName(device.ctx, target.image.Handle(), "DepthTarget");
    } else {
        Vk::Debug::SetImageName(device.ctx, target.image.Handle(), "WindowDepthTarget");
    }

    return {};
}


auto PresentationState::FindOrCreateDestination(const PresentationTarget& aux, bool primary) noexcept -> std::expected<DestinationVend, ErrorCode> {
    if (auto existing = destinations.Find(aux)) {
        return DestinationVend {.entry = &*existing, .created = false};
    }
    if (destinations.Full()) {
        return std::unexpected(DestinationError::TooManyWindows);
    }

    FrameDestinations::Window dest {};
    dest.target = &aux;

    if (!primary) {
        if (presentationMode != PresentationMode::NativeSwapchain) {
            return std::unexpected(DestinationError::NativeSwapchainRequired);
        }
        if (device.ctx.Device() == VK_NULL_HANDLE) {
            return std::unexpected(DestinationError::DeviceUnavailable);
        }

        const Extent2D extent     = aux.GetFramebufferExtent();
        auto           surfaceRes = CreateSurfaceFromNative(device.ctx.Instance().Handle(), aux.GetNativeSurface());
        if (!surfaceRes) {
            return std::unexpected(ErrorCode {surfaceRes.error()});
        }

        auto owned     = std::make_unique<Vk::SwapchainPresenter>();
        owned->surface = Vk::Surface(device.ctx.Instance().Handle(), surfaceRes->Release());
        if (owned->surface.Get() == VK_NULL_HANDLE || extent.width == 0 || extent.height == 0) {
            return std::unexpected(DestinationError::SurfaceUnusable);
        }
        if (auto initRes = owned->Init(device.ctx, device.allocator, extent.width, extent.height, true); !initRes) {
            return std::unexpected(initRes.error());
        }
        if (owned->GetPresentFormat() != presenter.GetPresentFormat()) {
            return std::unexpected(DestinationError::PresentFormatMismatch);
        }
        dest.presenter      = owned.get();
        dest.ownedPresenter = std::move(owned);
    } else {
        dest.presenter = &presenter;
    }

    if (auto entry = destinations.Attach(std::move(dest))) {
        return DestinationVend {.entry = &*entry, .created = true};
    }
    return std::unexpected(DestinationError::TooManyWindows);
}


auto PresentationState::TargetAttachment(const PresentationTarget& aux, const FrameExecution& frame) const noexcept -> std::optional<TargetKey> {
    if (!frame.frameOpen) {
        return std::nullopt;
    }
    const auto dest = destinations.Find(aux);
    if (!dest || !dest->acquired) {
        return std::nullopt;
    }
    const auto recording = destinations.FindRecording(dest->id);
    if (!recording || !recording->recorder.IsRecording()) {
        return std::nullopt;
    }
    return TargetKey::For(rendererId, frame.frameSerial, dest->id, dest->acquired->serial);
}


auto PresentationState::AcquireTarget(
        const PresentationTarget& aux, SceneBindings& bindings, const bool frameOpen, const uint64_t frameSerial,
        const FrameAddressBlock& addresses
    ) noexcept -> FrameOutcome<TargetKey> {
    if (!frameOpen) {
        return std::unexpected(DestinationError::NoActiveFrame);
    }

    auto found = FindOrCreateDestination(aux, &aux == &presentationTarget);
    if (!found) {
        return std::unexpected(found.error());
    }
    FrameDestinations::Window& dest = *found->entry;
    if (found->created) {
        Log("Window presenter created for {:p} (primary={}).", static_cast<const void*>(dest.target), dest.IsPrimary() ? 1 : 0);
    }

    // Rebuild an auxiliary swapchain before the renderer allocates its matching
    // scene-depth image. AcquireNext can still handle out-of-date images below.
    if (!dest.acquired && !dest.IsPrimary() && dest.Presenter().HasSwapchain()) {
        const Extent2D requested = aux.GetFramebufferExtent();
        const VkExtent2D current = dest.Presenter().Extent();
        if (requested.width != 0 && requested.height != 0 &&
            (requested.width != current.width || requested.height != current.height)) {
            if (auto rebuilt = dest.Presenter().Rebuild(requested.width, requested.height); !rebuilt) {
                return std::unexpected(rebuilt.error());
            }
        }
    }

    if (!dest.acquired) {
        if (auto depth = EnsureDepthTarget(dest, bindings); !depth) {
            return std::unexpected(depth.error());
        }
    }

    const auto acquired = AcquireDestinationImage(destinations, nextAcquisition, dest);
    if (!acquired) {
        return std::unexpected(acquired.error());
    }
    if (!acquired->has_value()) {
        return std::nullopt;
    }

    if (const auto existing = destinations.FindRecording(dest.id)) {
        if (!existing->recorder.IsRecording()) {
            return std::unexpected(DestinationError::ExpiredFrameTarget);
        }
    } else {
        Vk::SwapchainPresenter& destPresenter = dest.Presenter();

        // This is where a window's graphics command stream begins -- one stream
        // carrying the scene graph, its fork secondaries' setup, the Blit pass
        // and the UI pass -- so this is where BeginStream establishes its heap
        // state: both segments bound and the frame address block pushed, before
        // the first command. The state survives until the buffer is reset,
        // because HeapManager writes into one pair of device-addressable heap
        // buffers that are created once and never rebound with other contents.
        auto recording = bindings.BeginStream(destPresenter.SlotCommand(destPresenter.frameIndex), addresses);
        if (!recording) {
            dest.acquired.reset();
            return std::unexpected(recording.error());
        }

        // From here on the stream is the destination table's, and it only needs
        // the ID: the heap state lives on the command buffer, not in the type.
        destinations.AddRecording(dest.id, std::move(*recording).Release());
    }
    destinations.SetActive(dest.id);
    return TargetKey::For(rendererId, frameSerial, dest.id, dest.acquired->serial);
}


auto PresentationState::ResolveTarget(const TargetKey& target, const FrameExecution& frame, ResourceStore& resources) noexcept
    -> std::expected<ResolvedTarget, ErrorCode> {
    if (!frame.frameOpen) {
        return std::unexpected(DestinationError::NoActiveFrame);
    }
    if (target.renderer != rendererId || target.frame != frame.frameSerial || !target.valid) {
        return std::unexpected(DestinationError::ExpiredFrameTarget);
    }
    auto dest = destinations.Find(target.window);
    if (!dest || !dest->acquired || dest->acquired->serial != target.acquisition) {
        return std::unexpected(DestinationError::ExpiredFrameTarget);
    }
    auto recording = destinations.FindRecording(dest->id);
    if (!recording || !recording->recorder.IsRecording()) {
        return std::unexpected(DestinationError::ExpiredFrameTarget);
    }
    if (target.texture != TextureID {}) {
        const auto it = resources.renderTextures.find(target.texture);
        if (it == resources.renderTextures.end() || !it->second.image.Valid()) {
            return std::unexpected(DestinationError::RenderTextureUnavailable);
        }
        auto& texture = it->second;
        return ResolvedTarget {.window = *dest, .recorder = recording->recorder, .image = texture.image, .layout = texture.layout, .drawn = texture.drawn};
    }
    auto& image = *dest->acquired;
    return ResolvedTarget {.window = *dest, .recorder = recording->recorder, .image = image.image, .layout = image.layout, .drawn = image.drawn};
}


auto PresentationState::FrameCommand() const noexcept -> VkCommandBuffer {
    const auto active = destinations.Active();
    if (!active) {
        return VK_NULL_HANDLE;
    }
    const auto recording = destinations.FindRecording(active->id);
    return recording ? recording->recorder.Handle() : VK_NULL_HANDLE;
}


auto PresentationState::ReleaseTarget(const PresentationTarget& aux, std::atomic<bool>& deviceLost, DeviceLostPolicy deviceLostPolicy) noexcept
    -> std::expected<void, ErrorCode> {
    auto entry = destinations.Find(aux);
    if (!entry || entry->IsPrimary()) {
        return {};
    }
    // Finish the release whatever happens, and carry a failed drain out instead of
    // logging it into the void: the caller gets a code it can act on, and a loss is
    // reported by whatever recovery it triggers. Nothing is remembered here.
    std::expected<void, ErrorCode> outcome {};
    if (device.ctx.Device() != VK_NULL_HANDLE && !deviceLost.load(std::memory_order_acquire)) {
        if (const auto waited = Vk::WaitIdle(device.ctx.Device()); !waited) {
            if (IsDeviceLost(waited.error()) && deviceLostPolicy == DeviceLostPolicy::Terminate) {
                deviceLost.store(true, std::memory_order_release);
            }
            outcome = std::unexpected(AsFrameError(waited.error()));
        }
    }
    destinations.AbortRecording(entry->id);
    entry->depthTarget.Destroy(device.allocator);
    destinations.Detach(aux);
    return outcome;
}


void PresentationState::DestroyDestinations(Device& deviceRef, bool drainDevice) noexcept {
    (void)drainDevice;
    // No idle wait of its own: the only caller is Context::ReleaseDevice(),
    // and the paths that reach it differ exactly here -- Destroy() has just
    // drained the device (which is also how a deliberate reset through
    // IEngine::RecreateGraphicsDevice drains a *healthy* device before its
    // destinations go away), while recovery does not drain at all, because the
    // device it is releasing is already gone.
    destinations.AbortRecordings();
    for (auto& destination: destinations.Windows()) {
        if (!destination.IsPrimary()) {
            destination.depthTarget.Destroy(deviceRef.allocator);
        }
    }
    destinations.Clear();
    primaryDepthTarget.Destroy(deviceRef.allocator);
    presenter.Cleanup();
}

} // namespace ZHLN::Renderer
