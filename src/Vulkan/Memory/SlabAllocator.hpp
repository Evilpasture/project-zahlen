// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Vulkan/Execution/Commands.hpp"
#include "Vulkan/Memory/Allocator.hpp"
#include "Vulkan/Memory/BufferSpan.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <expected>
#include <limits>
#include <type_traits>
#include <utility>
#include <vector>

namespace ZHLN::Vk {

/// A free-list sub-allocator over a handful of mega-buffers, for GPU buffers
/// that are allocated and freed mid-run (emitter storage, billboard slots):
/// the dynamic counterpart to FrameArena's bump-only persistent region.
///
/// Freed spans are not reusable immediately. Retire() queues a block against
/// the frame serial that released it, and Sweep(completedThrough) returns
/// blocks to their page free lists only once every frame up to that serial
/// is known complete -- the same epoch discipline DeletionQueue applies to
/// whole allocations, at slice granularity. Pages are append-only and live
/// in deques, so a span's page never moves; teardown is one Release().
class SlabAllocator {
  public:
    static constexpr VkDeviceSize kDefaultPageBytes = 4 * 1024 * 1024;
    static constexpr VkDeviceSize kMinSplitBytes    = 256;

    template <typename T>
    [[nodiscard]] auto Allocate(
        Allocator& allocator, size_t count, BufferUsage usage, MemoryUsage memUsage,
        QueueSharing sharing = QueueSharing::Exclusive
    ) -> std::expected<BufferSpan<T>, ErrorCode> {
        return AllocateImpl<T>(allocator, count, usage, memUsage, 0, sharing);
    }

    template <typename T>
    [[nodiscard]] auto Allocate(
        Allocator& allocator, size_t count, BufferUsage usage, MemoryUsage memUsage, VkDeviceSize minAlignment,
        QueueSharing sharing = QueueSharing::Exclusive
    ) -> std::expected<BufferSpan<T>, ErrorCode> {
        return AllocateImpl<T>(allocator, count, usage, memUsage, minAlignment, sharing);
    }

    [[nodiscard]] auto AllocateBytes(
        Allocator& allocator, size_t bytes, BufferUsage usage, MemoryUsage memUsage,
        QueueSharing sharing = QueueSharing::Exclusive
    ) -> std::expected<BufferSpan<void>, ErrorCode> {
        return AllocateBytesImpl(allocator, bytes, usage, memUsage, 0, sharing);
    }

    [[nodiscard]] auto AllocateBytes(
        Allocator& allocator, size_t bytes, BufferUsage usage, MemoryUsage memUsage, VkDeviceSize minAlignment,
        QueueSharing sharing = QueueSharing::Exclusive
    ) -> std::expected<BufferSpan<void>, ErrorCode> {
        return AllocateBytesImpl(allocator, bytes, usage, memUsage, minAlignment, sharing);
    }

    /// Allocate and clear on the GPU in one fill, mirroring TypedBuffer::Zero:
    /// first use reads zeros rather than whatever a recycled block held. The
    /// fill runs on the caller's ring and the ring waits for it, so the span
    /// is readable the moment this returns.
    template <typename T, typename RingT>
        requires(!std::is_void_v<T>)
    [[nodiscard]] auto Zero(
        Allocator& allocator, RingT& cmdRing, size_t count, BufferUsage usage, QueueSharing sharing = QueueSharing::AnyQueue
    ) -> std::expected<BufferSpan<T>, ErrorCode> {
        static_assert(sizeof(T) % 4 == 0, "vkCmdFillBuffer clears whole 4-byte words, so a zeroed span's element size must be a multiple of 4");
        using enum BufferUsage;

        auto span = Allocate<T>(allocator, count, usage | TransferDst, MemoryUsage::GPUOnly, sharing);
        if (!span) [[unlikely]] {
            return std::unexpected(span.error());
        }
        auto cleared = ExecuteImmediate(cmdRing, [&](VkCommandBuffer cmd) -> void { FillBuffer(cmd, *span); });
        if (!cleared) [[unlikely]] {
            // The block was never handed to the GPU, so it may be reused at
            // once: serial 0 is older than any completedThrough the frame
            // loop sweeps with, and the next Sweep releases it.
            Retire(*span, 0);
            return std::unexpected(cleared.error());
        }
        return span;
    }

    /// Queue a span's block for reuse once `frameSerial` (and the frames
    /// after it that may still read it) have completed. See Sweep().
    template <typename T>
    void Retire(const BufferSpan<T>& span, uint64_t frameSerial) noexcept {
        RetireBytes(span.Page(), span.Offset(), static_cast<VkDeviceSize>(span.Size()), frameSerial);
    }

    void RetireBytes(const Buffer* page, VkDeviceSize offset, VkDeviceSize size, uint64_t frameSerial) noexcept {
        if (page == nullptr || size == 0) {
            return;
        }
        for (size_t bucketIndex = 0; bucketIndex < _buckets.size(); ++bucketIndex) {
            auto& bucket = _buckets[bucketIndex];
            for (size_t pageIndex = 0; pageIndex < bucket.pages.size(); ++pageIndex) {
                if (&bucket.pages[pageIndex].buffer == page) {
                    // The block returns at its aligned size -- the footprint the
                    // bump allocator actually consumed -- so reuse and splitting
                    // account in the same units allocation did.
                    _pending.push_back(Pending {bucketIndex, pageIndex, offset, AlignUp(size, bucket.alignment), frameSerial});
                    return;
                }
            }
        }
    }

    /// Return every retired block whose frame serial is older than
    /// `completedThrough` to its page free list. Called once per frame from
    /// the frame-begin path, with the serial the slot wait just proved
    /// complete.
    void Sweep(uint64_t completedThrough) noexcept {
        size_t kept = 0;
        for (size_t i = 0; i < _pending.size(); ++i) {
            const Pending pending = _pending[i];
            if (pending.serial < completedThrough) {
                _buckets[pending.bucket].pages[pending.page].freeList.push_back(Block {pending.offset, pending.size});
            } else {
                _pending[kept++] = pending;
            }
        }
        _pending.resize(kept);
    }

    /// Destroy every page. Blocks still pending retirement are simply part
    /// of the pages by now -- at teardown nothing reads them again.
    void Release(Allocator& allocator) noexcept {
        for (auto& bucket: _buckets) {
            for (auto& page: bucket.pages) {
                allocator.DestroyBuffer(page.buffer);
            }
        }
        _buckets.clear();
        _pending.clear();
    }

  private:
    struct Block {
        VkDeviceSize offset = 0;
        VkDeviceSize size   = 0;
    };

    struct Page {
        Buffer               buffer {};
        VkDeviceSize         capacity = 0;
        VkDeviceSize         bump     = 0;
        std::vector<Block>   freeList {};
    };

    struct Bucket {
        BufferUsage        usage     = BufferUsage::None;
        MemoryUsage        memory    = MemoryUsage::GPUOnly;
        QueueSharing       sharing   = QueueSharing::Exclusive;
        VkDeviceSize       alignment = 0;
        std::deque<Page>   pages {};
        size_t             current = 0;
    };

    struct Pending {
        size_t       bucket = 0;
        size_t       page   = 0;
        VkDeviceSize offset = 0;
        VkDeviceSize size   = 0;
        uint64_t     serial = 0;
    };

    template <typename T>
    [[nodiscard]] auto AllocateImpl(
        Allocator& allocator, size_t count, BufferUsage usage, MemoryUsage memUsage, VkDeviceSize minAlignment,
        QueueSharing sharing
    ) -> std::expected<BufferSpan<T>, ErrorCode> {
        if constexpr (std::is_void_v<T>) {
            return AllocateBytes(allocator, count, usage, memUsage, minAlignment, sharing)
                .transform([](BufferSpan<void>&& span) noexcept -> BufferSpan<T> {
                    return BufferSpan<T> {span.Page(), span.Offset(), static_cast<VkDeviceSize>(span.Size())};
                });
        } else {
            if (count == 0) {
                return std::unexpected(BufferCreationError::EmptyBuffer);
            }
            if (count > std::numeric_limits<size_t>::max() / sizeof(T)) {
                return std::unexpected(BufferCreationError::ElementCountOverflow);
            }
            const VkDeviceSize alignment = std::max<VkDeviceSize>(minAlignment, static_cast<VkDeviceSize>(alignof(T)));
            return AllocateBytesImpl(allocator, count * sizeof(T), usage, memUsage, alignment, sharing)
                .transform([](BufferSpan<void>&& span) noexcept -> BufferSpan<T> {
                    return BufferSpan<T> {span.Page(), span.Offset(), static_cast<VkDeviceSize>(span.Size())};
                });
        }
    }

    [[nodiscard]] auto AllocateBytesImpl(
        Allocator& allocator, size_t bytes, BufferUsage usage, MemoryUsage memUsage, VkDeviceSize alignment,
        QueueSharing sharing
    ) -> std::expected<BufferSpan<void>, ErrorCode> {
        if (bytes == 0) {
            return std::unexpected(BufferCreationError::EmptyBuffer);
        }
        VkDeviceSize effectiveAlignment = std::max<VkDeviceSize>(alignment, 16);
        // Acceleration structures demand 256-byte alignment from their backing
        // offset; Buffer::Create enforces it for the page itself, and the span
        // offset is kept to the same rule so no bucket order can break it.
        if ((static_cast<VkBufferUsageFlags>(usage) & VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR) != 0) {
            effectiveAlignment = std::max(effectiveAlignment, VkDeviceSize {256});
        }
        Bucket&            bucket             = BucketFor(usage, memUsage, sharing, effectiveAlignment);
        const VkDeviceSize alignedBytes       = AlignUp(static_cast<VkDeviceSize>(bytes), effectiveAlignment);

        // First fit over the free lists, current page first: blocks recycled
        // most recently tend to still be cache-warm in the driver's heap.
        const size_t pageCount = bucket.pages.size();
        for (size_t probe = 0; probe < pageCount; ++probe) {
            Page& page = bucket.pages[(bucket.current + probe) % pageCount];
            for (size_t i = 0; i < page.freeList.size(); ++i) {
                Block& block = page.freeList[i];
                if (block.size < alignedBytes) {
                    continue;
                }
                BufferSpan<void> span {&page.buffer, block.offset, static_cast<VkDeviceSize>(bytes)};
                if (block.size - alignedBytes >= std::max(kMinSplitBytes, effectiveAlignment)) {
                    block.offset += alignedBytes;
                    block.size -= alignedBytes;
                } else {
                    page.freeList.erase(page.freeList.begin() + static_cast<std::ptrdiff_t>(i));
                }
                return span;
            }
        }

        const VkDeviceSize at = AlignUp(bucket.pages.empty() ? VkDeviceSize {0} : bucket.pages[bucket.current].bump, effectiveAlignment);
        if (bucket.pages.empty() || at + alignedBytes > bucket.pages[bucket.current].capacity) {
            const VkDeviceSize pageBytes = std::max(kDefaultPageBytes, AlignUp(alignedBytes, VkDeviceSize {256}));
            auto               created   = Buffer::Create(allocator, pageBytes, usage, memUsage, effectiveAlignment, sharing);
            if (!created) [[unlikely]] {
                return std::unexpected(created.error());
            }
            bucket.pages.push_back(Page {std::move(*created), pageBytes, 0, {}});
            bucket.current = bucket.pages.size() - 1;
            BufferSpan<void> span {&bucket.pages.back().buffer, 0, static_cast<VkDeviceSize>(bytes)};
            bucket.pages.back().bump = alignedBytes;
            return span;
        }

        BufferSpan<void> span {&bucket.pages[bucket.current].buffer, at, static_cast<VkDeviceSize>(bytes)};
        bucket.pages[bucket.current].bump = at + alignedBytes;
        return span;
    }

    [[nodiscard]] auto BucketFor(BufferUsage usage, MemoryUsage memUsage, QueueSharing sharing, VkDeviceSize alignment) -> Bucket& {
        for (auto& bucket: _buckets) {
            if (bucket.usage == usage && bucket.memory == memUsage && bucket.sharing == sharing && bucket.alignment == alignment) {
                return bucket;
            }
        }
        _buckets.push_back(Bucket {.usage = usage, .memory = memUsage, .sharing = sharing, .alignment = alignment});
        return _buckets.back();
    }

    [[nodiscard]] static constexpr auto AlignUp(VkDeviceSize value, VkDeviceSize alignment) noexcept -> VkDeviceSize {
        return (value + alignment - 1) / alignment * alignment;
    }

    std::deque<Bucket>    _buckets {};
    std::vector<Pending>  _pending {};
};

} // namespace ZHLN::Vk
