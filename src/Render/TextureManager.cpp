// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Render/Log.hpp"
#include "Render/TextureManager.hpp"
#include "Vulkan/Pipeline/DescriptorHeap.hpp"
#include <Zahlen/Core/Reflection/Annotations.hpp>
#include <Core/EngineLog.hpp>
#include <Threading/Mutex.hpp>
#include <Core/ErrorCode.hpp>
#include <cstddef>
#include <cstring>
#include <format>

namespace ZHLN::Renderer {

enum class TextureUploadError : uint8_t {
    NoPixelData      ZHLN_ANNOTATION(ZHLN::Description<"Texture upload was handed no pixel data"> {}) = 1,
    InvalidTextureID ZHLN_ANNOTATION(ZHLN::Description<"Texture upload was handed a null or reserved system TextureID"> {}) = 2,
};

}

namespace ZHLN::Renderer {

#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#endif

TextureManager::TextureManager(
    Vk::Context&                                 ctx,
    Vk::Allocator&                               allocator,
    Vk::StagingRingBuffer&                       staging,
    Vk::CommandRing<Vk::QueueTags::Graphics, 8>& cmdRing,
    Vk::HeapManager&                           heapManager
) noexcept: _ctx(ctx), _allocator(allocator), _staging(staging), _cmdRing(cmdRing), _heapManager(heapManager) {
}

auto TextureManager::ReserveBindlessRegion() -> std::expected<void, ErrorCode> {
    const auto base = _heapManager.ReserveImageRange(kGlobalTextureSlots);
    if (!base) [[unlikely]] {
        return std::unexpected(base.error());
    }
    _bindlessBaseSlot = base->index;
    return {};
}

auto TextureManager::Upload2D(const void* data, uint32_t width, uint32_t height, VkFormat format, bool generateMips) -> std::expected<uint32_t, ErrorCode> {
    const size_t texelBytes = TextureTexelBytes(format);
    if (data == nullptr || texelBytes == 0u) {
        return std::unexpected(TextureUploadError::NoPixelData);
    }
    return Vk::TextureUploader(_ctx, _allocator, _staging, _cmdRing)
        .Upload2D({.data = data, .width = width, .height = height, .format = format, .texelBytes = texelBytes, .generateMips = generateMips})
        .and_then([&](Vk::TextureResource tex) -> std::expected<uint32_t, ErrorCode> {
            const auto index = Adopt(std::move(tex.image), tex.view);
            if (index) {
                Vk::Debug::SetImageName(_ctx, _slotImages[*index].Handle(), std::format("BindlessTexture{:03}", *index));
            }
            return index;
        });
}

auto TextureManager::UploadCubeSlot(const void* const* faceData, uint32_t size) -> std::expected<uint32_t, ErrorCode> {
    const std::span<const void* const, 6> faces {faceData, 6};

    return Vk::TextureUploader(_ctx, _allocator, _staging, _cmdRing)
        .UploadCube({.faceData = faces, .size = size, .format = VK_FORMAT_R8G8B8A8_UNORM})
        .and_then([&](Vk::TextureResource tex) -> std::expected<uint32_t, ErrorCode> {
            auto index = Adopt(std::move(tex.image), tex.view);
            if (index) {
                Vk::Debug::SetImageName(_ctx, _slotImages[*index].Handle(), std::format("BindlessCubeTexture{:03}", *index));
            }
            return index;
        });
}

auto TextureManager::UploadCube(const void* const* faceData, uint32_t size) -> std::expected<TextureID, ErrorCode> {
    return UploadCubeSlot(faceData, size).transform([&](uint32_t slot) {
        return RegisterAnonymous(slot, VK_FORMAT_R8G8B8A8_UNORM, size, size);
    });
}

auto TextureManager::UploadCubeWithID(TextureID handle, const void* const* faceData, uint32_t size) -> std::expected<void, ErrorCode> {
    if (!IsValidUserID(handle)) {
        return std::unexpected(TextureUploadError::InvalidTextureID);
    }
    return UploadCubeSlot(faceData, size).transform([&](uint32_t slot) {
        RegisterWithID(handle, slot, VK_FORMAT_R8G8B8A8_UNORM, size, size);
    });
}

auto TextureManager::UploadUnnamed(const void* pixels, uint32_t width, uint32_t height, VkFormat format, bool generateMips) -> std::expected<TextureID, ErrorCode> {
    return Upload2D(pixels, width, height, format, generateMips).transform([&](uint32_t slot) { return RegisterAnonymous(slot, format, width, height); });
}

#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif

namespace {
std::atomic<uint64_t> gNextAnonymousTextureID {1ull << 63};
} // namespace

auto TextureManager::IsValidUserID(TextureID handle) noexcept -> bool {
    return handle.IsValid() && TextureTag::Raw(handle) > TextureTag::Raw(SystemTextures::FlatNormal);
}

void TextureManager::RegisterWithID(TextureID handle, uint32_t bindlessIndex, VkFormat format, uint32_t width, uint32_t height) {
    const uint64_t raw     = TextureTag::Raw(handle);
    uint32_t       oldSlot = 0;
    bool           hadOld  = false;
    Lock(_mutex, [&] {
        uint32_t preservedRefCount       = 1;
        bool     preservedHasExternalRef = true;
        if (const auto existing = _textures.Find(raw)) {
            oldSlot                 = existing->gpuBindlessIndex;
            preservedRefCount       = existing->refCount;
            preservedHasExternalRef = existing->hasExternalRef;
            hadOld                  = true;
        }
        _textures.Insert(
            raw,
            TextureRecord {
                .textureID        = handle,
                .format           = format,
                .width            = width,
                .height           = height,
                .gpuBindlessIndex = bindlessIndex,
                .refCount         = preservedRefCount,
                .hasExternalRef   = preservedHasExternalRef,
            }
        );
    });
    if (hadOld) {
        ReleaseSlot(oldSlot);
    }
}

auto TextureManager::UploadWithID(TextureID handle, const void* pixels, uint32_t width, uint32_t height, VkFormat format, bool generateMips)
    -> std::expected<void, ErrorCode> {
    if (!IsValidUserID(handle)) {
        return std::unexpected(TextureUploadError::InvalidTextureID);
    }
    const auto slotRes = Upload2D(pixels, width, height, format, generateMips);
    if (!slotRes) {
        return std::unexpected(slotRes.error());
    }
    RegisterWithID(handle, *slotRes, format, width, height);
    return {};
}

auto TextureManager::RegisterAnonymous(uint32_t bindlessIndex, VkFormat format, uint32_t width, uint32_t height) -> TextureID {
    return Lock(_mutex, [&] {
        uint64_t id = 0;
        do {
            id = gNextAnonymousTextureID.fetch_add(1, std::memory_order_relaxed);
        } while (id <= TextureTag::Raw(SystemTextures::FlatNormal) || _textures.Find(id).has_value());

        const auto handle = TextureID {id};
        _textures.Insert(id, TextureRecord {.textureID = handle, .format = format, .width = width, .height = height, .gpuBindlessIndex = bindlessIndex});
        return handle;
    });
}

uint32_t TextureManager::GetBindlessIndex(TextureID handle) const noexcept {
    if (!handle) {
        return kFallbackWhiteTextureIndex;
    }

    const auto id = TextureTag::Raw(handle);
    return Lock(_mutex, [&]() -> uint32_t {
        if (const auto record = _textures.Find(id)) {
            return record->gpuBindlessIndex;
        }

        if constexpr (isDev) {
            if (_missingIDWarningCount++ < 5) {
                Log(
                    "TextureID {:#X} was not found in registry! "
                    "Did you pass a raw integer instead of a registered asset handle?",
                    id
                );
            }
        }

        return kFallbackWhiteTextureIndex;
    });
}

void TextureManager::Retain(TextureID handle) noexcept {
    if (!IsValidUserID(handle)) {
        return;
    }
    const uint64_t id = TextureTag::Raw(handle);
    Lock(_mutex, [&] {
        if (auto record = _textures.Find(id)) {
            ++record->refCount;
        }
    });
}

bool TextureManager::Release(TextureID handle) noexcept {
    if (!IsValidUserID(handle)) {
        return false;
    }
    const uint64_t id       = TextureTag::Raw(handle);
    const auto     released = Lock(_mutex, [&]() -> std::optional<uint32_t> {
        auto record = _textures.Find(id);
        if (!record) {
            return std::nullopt;
        }
        if (record->refCount > 1) {
            --record->refCount;
            return std::nullopt;
        }
        const uint32_t bindlessIndex = record->gpuBindlessIndex;
        _textures.Erase(id);
        return bindlessIndex;
    });

    if (released) {
        ReleaseSlot(*released);
        return true;
    }
    return false;
}

void TextureManager::ClearExternalRef(TextureID handle) noexcept {
    (void)Unload(handle);
}

bool TextureManager::Unload(TextureID handle) {
    if (!IsValidUserID(handle)) {
        return false;
    }

    const uint64_t id       = TextureTag::Raw(handle);
    const auto     released = Lock(_mutex, [&]() -> std::optional<uint32_t> {
        auto record = _textures.Find(id);
        if (!record || !record->hasExternalRef) {
            return std::nullopt;
        }
        record->hasExternalRef = false;
        if (record->refCount > 1) {
            --record->refCount;
            return std::nullopt;
        }
        const uint32_t bindlessIndex = record->gpuBindlessIndex;
        _textures.Erase(id);
        return bindlessIndex;
    });

    if (released) {
        ReleaseSlot(*released);
        return true;
    }
    return false;
}

void TextureManager::Clear() {
    ZHLN::Array<uint32_t> released;
    Lock(_mutex, [&] {
        released.reserve(_textures.Size());
        _textures.ForEach([&](uint64_t, TextureRecord& record) { released.push_back(record.gpuBindlessIndex); });
        _textures.Clear();
    });
    for (const uint32_t bindlessIndex: released) {
        ReleaseSlot(bindlessIndex);
    }
}

TextureManager::~TextureManager() {
    DestroyAllSlots();
}

void TextureManager::DestroyAllSlots() noexcept {
    _slotViews.clear();
    for (auto& pending: _pendingFrees) {
        for (auto& released: pending) {
            released.view = {};
        }
    }
    for (auto& image: _slotImages) {
        _allocator.DestroyImage(image);
    }
    _slotImages.clear();
    for (auto& pending: _pendingFrees) {
        for (auto& released: pending) {
            _allocator.DestroyImage(released.image);
        }
        pending.clear();
    }
    _nextSlotIndex    = 0;
    _bindlessBaseSlot = 0;
    _freeSlots.clear();
}

void TextureManager::Reset() {
    DestroyAllSlots();
    Lock(_mutex, [&] { _textures.ForEach([&](uint64_t, TextureRecord& record) { record.gpuBindlessIndex = kFallbackWhiteTextureIndex; }); });
}

auto TextureManager::AdoptTexture(Vk::Image image, Vk::ImageView view, uint32_t width, uint32_t height) -> std::expected<TextureID, ErrorCode> {
    const VkFormat format = view.Format();
    return Adopt(std::move(image), view).transform([&](uint32_t slot) { return RegisterAnonymous(slot, format, width, height); });
}

auto TextureManager::AdoptTextureWithID(TextureID handle, Vk::Image image, Vk::ImageView view, uint32_t width, uint32_t height)
    -> std::expected<void, ErrorCode> {
    if (!IsValidUserID(handle)) {
        _allocator.DestroyImage(image);
        return std::unexpected(TextureUploadError::InvalidTextureID);
    }
    const VkFormat format = view.Format();
    return Adopt(std::move(image), view).transform([&](uint32_t slot) { RegisterWithID(handle, slot, format, width, height); });
}

auto TextureManager::Adopt(Vk::Image image, Vk::ImageView view) -> std::expected<uint32_t, ErrorCode> {
    uint32_t index = 0;
    if (!_freeSlots.empty()) {
        index = _freeSlots.back();
        _freeSlots.pop_back();
    } else {
        if (_nextSlotIndex >= kGlobalTextureSlots) [[unlikely]] {
            // Kept, unlike the other log-and-return sites: nothing between here
            // and the frame boundary reports this code, so dropping the line would
            // leave a refused upload with no trace at all.
            kRenderLog.Error("Global texture slots exhausted (slots={}, upload=refused)", kGlobalTextureSlots);

            _allocator.DestroyImage(image);
            return std::unexpected(Vk::DescriptorHeapError::ResourceSlotsExhausted);
        }
        index = _nextSlotIndex++;
    }

    if (_slotImages.size() <= index) {
        _slotImages.resize(static_cast<size_t>(index) + 1);
        _slotViews.resize(static_cast<size_t>(index) + 1);
    }

    WriteSlotToHeap(index, view);
    _slotViews[index]  = view;
    _slotImages[index] = std::move(image);
    return index;
}

void TextureManager::RetireBatch(ZHLN::Array<ReleasedSlot>& pending) noexcept {
    for (auto& released: pending) {
        WriteSlotToHeap(released.index, _slotViews[kFallbackWhiteTextureIndex]);
        released.view = {};
        _allocator.DestroyImage(released.image);
        _freeSlots.push_back(released.index);
    }
    pending.clear();
}

void TextureManager::BeginFrame(uint32_t frameIndex) noexcept {
    _frameIndex = Vk::FrameSlot(frameIndex);

    RetireBatch(_pendingFrees[_frameIndex]);
}

void TextureManager::RetireAll() noexcept {
    for (auto& pending: _pendingFrees) {
        RetireBatch(pending);
    }
}

void TextureManager::ReleaseSlot(uint32_t bindlessIndex) noexcept {
    if (bindlessIndex <= kFallbackNormalTextureIndex || bindlessIndex >= _slotImages.size()) [[unlikely]] {
        return;
    }
    if (!_slotImages[bindlessIndex].Valid()) {
        return;
    }

    _pendingFrees[_frameIndex].push_back(
        ReleasedSlot {.index = bindlessIndex, .image = std::move(_slotImages[bindlessIndex]), .view = _slotViews[bindlessIndex]}
    );
}

void TextureManager::NameSlots() noexcept {
    for (size_t i = 0; i < _slotImages.size(); ++i) {
        if (!_slotImages[i].Valid()) {
            continue;
        }
        Vk::Debug::SetImageName(_ctx, _slotImages[i].Handle(), std::format("BindlessTexture{:03}", i));
    }
}

void TextureManager::WriteSlotToHeap(uint32_t bindlessIndex, Vk::ImageView view) noexcept {
    _heapManager.BindImage(Vk::TextureSlotID {_bindlessBaseSlot + bindlessIndex}, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
}

} // namespace ZHLN::Renderer
