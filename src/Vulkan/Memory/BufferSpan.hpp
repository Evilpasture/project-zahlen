// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Vulkan/Execution/Barriers.hpp"
#include "Vulkan/Memory/Allocator.hpp"
#include "Vulkan/Memory/BufferSlice.hpp"
#include "Vulkan/Memory/DeviceAddress.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <type_traits>

namespace ZHLN::Vk {

/// A typed, non-owning view of one sub-allocation inside a buffer owned by an
/// arena (FrameArena or SlabAllocator). This is the ergonomic half of
/// TypedBuffer -- Handle(), Address(), Count(), Map(), the Sync*/BarrierFor*
/// verbs -- with the ownership taken out: a span names where its bytes live
/// and never destroys them. Destroying the backing page is the arena's one
/// job, done once at device teardown.
///
/// A span stays valid as long as its page does. Pages are never moved or
/// reused under a live span: FrameArena persistent allocations are bump-only
/// for the device's lifetime, and SlabAllocator only reissues a block after
/// its frame has completed (see Retire/Sweep there). Callers therefore never
/// do offset arithmetic -- the span carries it.
template <typename T>
class BufferSpan {
  public:
    using ValueType = T;
    using Mapped    = std::conditional_t<std::is_void_v<T>, Buffer::MappedRegion, MappedRegion<T>>;

    BufferSpan() = default;
    BufferSpan(Buffer* page, VkDeviceSize offset, VkDeviceSize size) noexcept:
        _page(page), _offset(offset), _size(size) {
    }

    [[nodiscard]] auto Handle() const noexcept -> VkBuffer {
        return _page != nullptr ? _page->Handle() : VK_NULL_HANDLE;
    }
    [[nodiscard]] auto Address() const noexcept -> DeviceAddress<T> {
        return DeviceAddress<T> {_page != nullptr ? _page->Address().Get() + _offset : VkDeviceAddress {0}};
    }
    [[nodiscard]] auto Offset() const noexcept -> VkDeviceSize {
        return _offset;
    }
    /// Bytes in the view. TypedBuffer calls this Size() too, so the vocabularies
    /// stay interchangeable at call sites.
    [[nodiscard]] auto Size() const noexcept -> size_t {
        return static_cast<size_t>(_size);
    }
    /// Elements in the view; for BufferSpan<void> this is the byte size, matching
    /// what the untyped buffer would have answered.
    [[nodiscard]] auto Count() const noexcept -> size_t {
        if constexpr (std::is_void_v<T>) {
            return static_cast<size_t>(_size);
        } else {
            return static_cast<size_t>(_size / sizeof(T));
        }
    }
    [[nodiscard]] auto Valid() const noexcept -> bool {
        return _page != nullptr && _page->Valid();
    }
    explicit operator bool() const noexcept {
        return Valid();
    }

    /// The untyped view, for the code that treats a span as bytes and a handle.
    [[nodiscard]] auto Slice() const noexcept -> BufferSlice {
        return BufferSlice {*this};
    }
    [[nodiscard]] auto Untyped() const noexcept -> const Buffer& {
        return *_page;
    }
    /// The backing page this view borrows from. Only the owning allocator
    /// (arena/slab) reads it, to find the page a retirement belongs to.
    [[nodiscard]] auto Page() const noexcept -> Buffer* {
        return _page;
    }

    [[nodiscard]] auto Map(Allocator& allocator) noexcept -> std::expected<Mapped, ErrorCode> {
        static Buffer       kEmpty {};
        Buffer&             page = _page != nullptr ? *_page : kEmpty;
        auto                region = page.MapRange(allocator, _offset, _size);
        if (!region) [[unlikely]] {
            return std::unexpected(region.error());
        }
        if constexpr (std::is_void_v<T>) {
            return std::move(*region);
        } else {
            return Mapped {std::move(*region), Count()};
        }
    }
    void Flush(Allocator& allocator, VkDeviceSize offset = 0, VkDeviceSize size = VK_WHOLE_SIZE) noexcept {
        if (_page != nullptr) {
            _page->Flush(allocator, _offset + offset, size);
        }
    }

    void SyncForComputeRead(VkCommandBuffer cmd) const noexcept {
        BarrierForComputeRead().Record(cmd);
    }
    void SyncForComputeReadWrite(VkCommandBuffer cmd) const noexcept {
        BarrierForComputeReadWrite().Record(cmd);
    }
    void SyncForIndirectRead(VkCommandBuffer cmd) const noexcept {
        BarrierForIndirectRead().Record(cmd);
    }
    void SyncComputeForTransferWrite(VkCommandBuffer cmd) const noexcept {
        BarrierComputeForTransferWrite().Record(cmd);
    }
    void SyncIndirectForTransferWrite(VkCommandBuffer cmd) const noexcept {
        BarrierIndirectForTransferWrite().Record(cmd);
    }
    void SyncCopyWriteToWrite(VkCommandBuffer cmd, VkDeviceSize offset, VkDeviceSize size) const noexcept {
        BarrierCopyWriteToWrite(offset, size).Record(cmd);
    }

    [[nodiscard]] auto BarrierForComputeRead() const noexcept -> BufferBarrier {
        return BufferBarrier::ComputeWriteToRead(Slice());
    }
    [[nodiscard]] auto BarrierForComputeReadWrite() const noexcept -> BufferBarrier {
        return BufferBarrier::TransferToCompute(Slice());
    }
    [[nodiscard]] auto BarrierForIndirectRead() const noexcept -> BufferBarrier {
        return BufferBarrier::ComputeToIndirect(Slice());
    }
    [[nodiscard]] auto BarrierComputeForTransferWrite() const noexcept -> BufferBarrier {
        return BufferBarrier::ComputeToTransfer(Slice());
    }
    [[nodiscard]] auto BarrierIndirectForTransferWrite() const noexcept -> BufferBarrier {
        return BufferBarrier::IndirectToTransfer(Slice());
    }
    [[nodiscard]] auto BarrierCopyWriteToWrite(VkDeviceSize offset, VkDeviceSize size) const noexcept -> BufferBarrier {
        return BufferBarrier::CopyWriteToWrite(Handle(), _offset + offset, size);
    }

  private:
    Buffer*      _page   = nullptr;
    VkDeviceSize _offset = 0;
    VkDeviceSize _size   = 0;
};

template <typename T>
BufferSlice::BufferSlice(const BufferSpan<T>& span) noexcept:
    BufferSlice(
        span.Handle(), span.Page() != nullptr ? span.Page()->Address().Get() : VkDeviceAddress {0}, span.Offset(),
        static_cast<VkDeviceSize>(span.Size())
    ) {
}

/// Fill one 4-byte word pattern into a span, span-relative: the span's
/// offset is folded in here so call sites never do offset math. This overload
/// wins over FillBuffer's generic NamesBuffer template for spans (the generic
/// one fills from the page start, which would be wrong), and the generic one
/// still serves owning buffers.
template <typename T, typename U = uint32_t>
void FillBuffer(VkCommandBuffer cmd, const BufferSpan<T>& span, VkDeviceSize offset = 0, U data = 0) {
    static_assert(sizeof(U) % 4 == 0, "Type must be 4-byte aligned for vkCmdFillBuffer");
    vkCmdFillBuffer(cmd, span.Handle(), span.Offset() + offset, span.Size() - offset, *reinterpret_cast<const uint32_t*>(&data));
}

} // namespace ZHLN::Vk
