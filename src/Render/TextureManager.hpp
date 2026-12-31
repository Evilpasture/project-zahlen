// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Vulkan/Header.hpp"

#include "Vulkan/Rendering.hpp"
#include <Zahlen/Core/Array.hpp>
#include <Zahlen/Core/HashMap.hpp>
#include <Core/Error.hpp>
#include <Zahlen/Render/IDs.hpp>
#include <Threading/Mutex.hpp>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <expected>
#include <string>
#include <string_view>

namespace ZHLN::Vk {
class HeapManager;
}

namespace ZHLN::Renderer {

static constexpr uint32_t kGlobalTextureSlots = 32768;

static constexpr uint32_t kFallbackBlackTextureIndex  = 0;
static constexpr uint32_t kFallbackWhiteTextureIndex  = 1;
static constexpr uint32_t kFallbackNormalTextureIndex = 2;

[[nodiscard]] constexpr VkFormat Rgba8Format(bool isSRGB) noexcept {
    return isSRGB ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
}

// The generic uploader handles only renderer-exposed RGBA texture formats.
// Keeping the byte size beside those public formats prevents an HDR upload
// from being silently truncated to the old four-byte RGBA8 staging size.
[[nodiscard]] constexpr size_t TextureTexelBytes(VkFormat format) noexcept {
    switch (format) {
        case VK_FORMAT_R8G8B8A8_UNORM:
        case VK_FORMAT_R8G8B8A8_SRGB:
            return 4u;
        case VK_FORMAT_R16G16B16A16_SFLOAT:
            return 8u;
        default:
            return 0u;
    }
}


class TextureManager {
  public:
    TextureManager(
        Vk::Context&                                 ctx,
        Vk::Allocator&                               allocator,
        Vk::StagingRingBuffer&                       staging,
        Vk::CommandRing<Vk::QueueTags::Graphics, 8>& cmdRing,
        Vk::HeapManager&                           heapManager
    ) noexcept;
    ~TextureManager();
    TextureManager(const TextureManager&)                    = delete;
    auto operator=(const TextureManager&) -> TextureManager& = delete;
    TextureManager(TextureManager&&)                         = delete;
    auto operator=(TextureManager&&) -> TextureManager&      = delete;

    [[nodiscard]] auto     ReserveBindlessRegion() -> std::expected<void, ErrorCode>;
    [[nodiscard]] uint32_t BindlessBaseSlot() const noexcept {
        return _bindlessBaseSlot;
    }
    [[nodiscard]] Vk::TextureSlotID BindlessBaseSlotID() const noexcept {
        return Vk::TextureSlotID {_bindlessBaseSlot};
    }

    [[nodiscard]] auto UploadUnnamed(const void* pixels, uint32_t width, uint32_t height, VkFormat format, bool generateMips = true)
        -> std::expected<TextureID, ErrorCode>;
    [[nodiscard]] auto UploadWithID(TextureID id, const void* pixels, uint32_t width, uint32_t height, VkFormat format, bool generateMips = true)
        -> std::expected<void, ErrorCode>;
    [[nodiscard]] auto UploadCube(const void* const* faceData, uint32_t size) -> std::expected<TextureID, ErrorCode>;
    [[nodiscard]] auto UploadCubeWithID(TextureID id, const void* const* faceData, uint32_t size) -> std::expected<void, ErrorCode>;
    [[nodiscard]] auto AdoptTexture(Vk::Image image, Vk::ImageView view, uint32_t width, uint32_t height) -> std::expected<TextureID, ErrorCode>;
    [[nodiscard]] auto AdoptTextureWithID(TextureID id, Vk::Image image, Vk::ImageView view, uint32_t width, uint32_t height)
        -> std::expected<void, ErrorCode>;

    [[nodiscard]] uint32_t GetBindlessIndex(TextureID handle) const noexcept;
    void                   Retain(TextureID handle) noexcept;
    // Decrements refCount; frees and returns true only when refCount hits 0.
    [[nodiscard]] bool     Release(TextureID handle) noexcept;
    // Marks the creator's direct ref released after virtual-resource replay.
    void                   ClearExternalRef(TextureID handle) noexcept;
    // Releases the creator's direct ref (at most once); returns true when freed.
    bool                   Unload(TextureID handle);
    void                   Clear();

    void RetireAll() noexcept;
    void Reset();

    [[nodiscard]] auto
        Upload2D(const void* data, uint32_t width, uint32_t height, VkFormat format, bool generateMips = true) -> std::expected<uint32_t, ErrorCode>;
    [[nodiscard]] auto Adopt(Vk::Image image, Vk::ImageView view) -> std::expected<uint32_t, ErrorCode>;
    void               BeginFrame(uint32_t frameIndex) noexcept;
    void               ReleaseSlot(uint32_t bindlessIndex) noexcept;

    [[nodiscard]] auto SlotCount() const noexcept -> size_t {
        return _slotImages.size();
    }
    [[nodiscard]] const Vk::Image& Image(uint32_t slot) const noexcept {
        return _slotImages[slot];
    }
    [[nodiscard]] const Vk::ImageView& View(uint32_t slot) const noexcept {
        return _slotViews[slot];
    }

    [[nodiscard]] auto Slice(uint32_t slot, VkExtent2D extent) const noexcept -> Vk::ImageSlice {
        return Vk::ImageSlice {_slotViews[slot], {extent.width, extent.height, 1}};
    }
    void NameSlots() noexcept;

  private:
    struct TextureRecord {
        TextureID textureID {};
        VkFormat  format           = VK_FORMAT_UNDEFINED;
        uint32_t  width            = 0;
        uint32_t  height           = 0;
        uint32_t  gpuBindlessIndex = kFallbackWhiteTextureIndex;
        // Self-owned pool refcount: creator holds hasExternalRef (+1) and each
        // retaining MaterialID slot or caller Retain() adds +1.
        uint32_t  refCount         = 1;
        bool      hasExternalRef   = true;
    };

    struct ReleasedSlot {
        uint32_t      index = 0;
        Vk::Image     image;
        Vk::ImageView view;
    };

    [[nodiscard]] static auto IsValidUserID(TextureID handle) noexcept -> bool;
    [[nodiscard]] auto        UploadCubeSlot(const void* const* faceData, uint32_t size) -> std::expected<uint32_t, ErrorCode>;
    [[nodiscard]] TextureID   RegisterAnonymous(uint32_t bindlessIndex, VkFormat format, uint32_t width, uint32_t height);
    void                      RegisterWithID(TextureID handle, uint32_t bindlessIndex, VkFormat format, uint32_t width, uint32_t height);
    void                        WriteSlotToHeap(uint32_t bindlessIndex, Vk::ImageView view) noexcept;
    void                        RetireBatch(ZHLN::Array<ReleasedSlot>& pending) noexcept;
    void                        DestroyAllSlots() noexcept;

    Vk::Context&                                 _ctx;
    Vk::Allocator&                               _allocator;
    Vk::StagingRingBuffer&                       _staging;
    Vk::CommandRing<Vk::QueueTags::Graphics, 8>& _cmdRing;
    Vk::HeapManager&                           _heapManager;

    uint32_t _bindlessBaseSlot = 0;
    uint32_t _frameIndex       = 0;

    ZHLN::Array<Vk::Image> _slotImages;

    std::deque<Vk::ImageView>                                  _slotViews;
    uint32_t                                                   _nextSlotIndex = 0;
    ZHLN::Array<uint32_t>                                      _freeSlots;
    std::array<ZHLN::Array<ReleasedSlot>, Vk::kFramesInFlight> _pendingFrees;

    HashMap<uint64_t, TextureRecord> _textures;

    mutable Mutex    _mutex {};
    mutable uint32_t _missingIDWarningCount = 0;
};

} // namespace ZHLN::Renderer
