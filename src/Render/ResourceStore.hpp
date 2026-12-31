// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Render/FrameResources.hpp"
#include "Render/GeometryManager.hpp"
#include "Render/JointRangeAllocator.hpp"
#include "Render/Material.hpp"
#include "Render/PipelineRegistry.hpp"
#include "Render/SceneBindings.hpp"
#include "Render/TextureManager.hpp"
#include "Render/VirtualResources.hpp"
#include "Vulkan/Pipeline/ComputePass.hpp"
#include "Vulkan/Rendering.hpp"
#include <Zahlen/Core/Defer.hpp>
#include <Core/ErrorCode.hpp>
#include <Zahlen/Render/Types.hpp>
#include <cstdint>
#include <expected>
#include <span>
#include <unordered_map>

namespace ZHLN::Renderer {

class FrameExecution;

/// Everything the renderer allocates once and hands out by ID: the texture
/// manager behind the bindless heap, the geometry pool, the material
/// pipeline registry, the joint palette allocator and its morph-delta
/// buffer, the render textures, and the virtual resource state a
/// device-lost recovery extracts and re-uploads. Texture uploads name the
/// heap manager directly at construction; nothing here owns a heap.
struct ResourceStore {
    Device&          device;
    Vk::HeapManager& heaps;
    SceneBindings&   bindings;

    TextureManager     textureManager;
    GeometryManager    geometry;
    PipelineRegistry   pipelines;
    JointRangeAllocator jointAllocator {FrameResources::kJointPaletteCapacity};
    Vk::BufferSpan<float> morphDeltasBuffer;  // slab-owned; see Device::dynamicSlab

    struct RenderTexture {
        Vk::ImageSlice image;

        Vk::AttachmentView   attachmentView;
        Vk::AttachmentLayout layout = Vk::AttachmentLayout::Undefined;
        bool                 drawn  = false;
    };
    std::unordered_map<TextureID, RenderTexture> renderTextures;

    // The container stays private to this store: users that need a render
    // texture by ID (destination resolution, UI execute) ask by ID.
    [[nodiscard]] auto FindRenderTexture(TextureID id) noexcept -> RenderTexture* {
        const auto it = renderTextures.find(id);
        return it == renderTextures.end() ? nullptr : &it->second;
    }
    [[nodiscard]] auto FindRenderTexture(TextureID id) const noexcept -> const RenderTexture* {
        const auto it = renderTextures.find(id);
        return it == renderTextures.end() ? nullptr : &it->second;
    }

    VirtualResourceState virtualResources;

    ResourceStore(Device& deviceRef, Vk::HeapManager& heapsRef, SceneBindings& bindingsRef) noexcept:
        device(deviceRef),
        heaps(heapsRef),
        bindings(bindingsRef),
        textureManager(device.ctx, device.allocator, device.stagingRingBuffer, device.graphicsCmdRing, heapsRef),
        geometry(device.ctx, device.allocator, device.transferRingBuffer, device.transferCmdRing, device.deletionQueue),
        pipelines(device.ctx, heapsRef, device.pipelineBinaries, bindings.sceneHeapMappings, device.deletionQueue) {
    }

    void RegisterMaterialUnrecorded(MaterialID id, Material mat) noexcept;

    [[nodiscard]] auto UploadTexture2DWithID(
        TextureID id, Extent2D extent, std::span<const std::byte> pixels, TextureFormat format, MipMode mips
    ) -> std::expected<void, ErrorCode>;

    [[nodiscard]] auto CreateRenderTextureImpl(TextureID explicitID, Extent2D extent, TextureFormat format) noexcept
        -> std::expected<TextureID, ErrorCode>;
    [[nodiscard]] auto CreateRenderTexture(Extent2D extent, TextureFormat format) noexcept -> std::expected<TextureID, ErrorCode>;
    [[nodiscard]] auto CreateRenderTextureWithID(TextureID id, Extent2D extent, TextureFormat format) noexcept -> std::expected<void, ErrorCode>;
    auto               DestroyRenderTexture(TextureID handle) noexcept -> bool;

    // The joint palette buffers in FrameExecution::frames and this store's
    // morph-delta buffer are allocated together, and roll back together.
    [[nodiscard]] std::expected<void, ErrorCode> InitSkeletalAnimationResources(FrameResources& frames);

    template <typename Declared, Vk::ShaderProgram... Modules, typename PushT>
    [[nodiscard]] auto BakeComputeTexture2D(const Vk::DynamicComputePass& pass, uint32_t width, uint32_t height, VkFormat format, const PushT& push)
        -> std::expected<uint32_t, ErrorCode>;

    // The resources half of Session::Release(): every pool retires
    // what it owns into the device's deletion queue, the texture manager
    // resets, the render textures go away, and the morph-delta buffer is
    // destroyed against the caller's allocator.
    void Release() noexcept;
};

template <typename Declared, Vk::ShaderProgram... Modules, typename PushT>
auto ResourceStore::BakeComputeTexture2D(const Vk::DynamicComputePass& pass, uint32_t width, uint32_t height, VkFormat format, const PushT& push)
    -> std::expected<uint32_t, ErrorCode> {
    static_assert(Vk::GpuTriviallyCopyable<PushT>);
    const auto imageConfig = Vk::ImageConfig::Texture2D({width, height}, format, Vk::ImageUsage::Storage | Vk::ImageUsage::Sampled);
    return Vk::Image::Create(device.allocator, imageConfig).and_then([&](Vk::Image image) -> std::expected<uint32_t, ErrorCode> {
        defer                   _([&] { device.allocator.DestroyImage(image); });
        const Vk::ImageView     view      = image.View();
        auto                    heapScope = heaps.CreateImmediateScope();
        const Vk::HeapBlockBase block     = heapScope.WriteParameters<Declared>(bindings.bakeHeapBindings, Vk::Slot<"outTexture">(view));

        if (auto immediate = Vk::ExecuteImmediate(
                device.graphicsCmdRing,
                [&](VkCommandBuffer cmd) -> auto {
                    heapScope.Bind(cmd);
                    view.DiscardTo<VK_IMAGE_LAYOUT_GENERAL>(cmd);
                    pass.DispatchHeapIndexedThreads<Modules...>(cmd, block, width, height, 1, push);
                    view.Transition<VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL>(cmd);
                }
            );
            !immediate) [[unlikely]] {
            return std::unexpected(immediate.error());
        }
        return textureManager.Adopt(std::move(image), view);
    });
}

} // namespace ZHLN::Renderer
