// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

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

namespace ZHLN::Vk {

/// Which bump region an allocation comes from. Persistent spans are handed
/// out once (per-frame-in-flight buffers at init) and never move or recycle:
/// their addresses are stable for the life of the arena, which is what makes
/// them safe to freeze into a command stream's heap inheritance at
/// BeginStream time. Transient spans rewind at ResetTransient() and are for
/// scratch that lives inside one frame only -- never freeze those.
enum class ArenaRegion : uint8_t {
    Persistent,
    Transient,
};

/// A paged bump arena for frame-transient buffers: one arena per
/// frame-in-flight slot, sub-allocating BufferSpan views out of lazily
/// created page buffers bucketed by (usage, memory, sharing, alignment,
/// region). Growth is by appending pages, never by moving existing spans, so
/// a span taken in an earlier frame -- or frozen into an already-recorded
/// stream -- keeps naming the same bytes. Pages live in deques precisely so
/// the Buffer objects spans point at never move either.
///
/// This replaces the standalone per-slot allocations every subsystem used to
/// create and destroy itself: the arena owns the handles, subsystems hold
/// spans, and teardown is one Release() per arena on Device.
class FrameArena {
  public:
    static constexpr VkDeviceSize kDefaultPageBytes = 4 * 1024 * 1024;

    template <typename T>
    [[nodiscard]] auto Allocate(
        Allocator& allocator, size_t count, BufferUsage usage, MemoryUsage memUsage,
        QueueSharing sharing = QueueSharing::Exclusive, ArenaRegion region = ArenaRegion::Persistent
    ) -> std::expected<BufferSpan<T>, ErrorCode> {
        return AllocateImpl<T>(allocator, count, usage, memUsage, 0, sharing, region);
    }

    template <typename T>
    [[nodiscard]] auto Allocate(
        Allocator& allocator, size_t count, BufferUsage usage, MemoryUsage memUsage, VkDeviceSize minAlignment,
        QueueSharing sharing = QueueSharing::Exclusive, ArenaRegion region = ArenaRegion::Persistent
    ) -> std::expected<BufferSpan<T>, ErrorCode> {
        return AllocateImpl<T>(allocator, count, usage, memUsage, minAlignment, sharing, region);
    }

    [[nodiscard]] auto AllocateBytes(
        Allocator& allocator, size_t bytes, BufferUsage usage, MemoryUsage memUsage,
        QueueSharing sharing = QueueSharing::Exclusive, ArenaRegion region = ArenaRegion::Persistent
    ) -> std::expected<BufferSpan<void>, ErrorCode> {
        return AllocateBytesImpl(allocator, bytes, usage, memUsage, 0, sharing, region);
    }

    [[nodiscard]] auto AllocateBytes(
        Allocator& allocator, size_t bytes, BufferUsage usage, MemoryUsage memUsage, VkDeviceSize minAlignment,
        QueueSharing sharing = QueueSharing::Exclusive, ArenaRegion region = ArenaRegion::Persistent
    ) -> std::expected<BufferSpan<void>, ErrorCode> {
        return AllocateBytesImpl(allocator, bytes, usage, memUsage, minAlignment, sharing, region);
    }

    /// Rewind every transient bucket to its first page. Persistent spans are
    /// untouched -- that is the point of the split.
    void ResetTransient() noexcept {
        for (auto& bucket: _buckets) {
            if (bucket.region == ArenaRegion::Transient) {
                bucket.current = 0;
                bucket.bump    = 0;
            }
        }
    }

    /// Destroy every page. The one destruction loop for everything this arena
    /// ever handed out; Device calls it at teardown, after every subsystem
    /// that held spans has released.
    void Release(Allocator& allocator) noexcept {
        for (auto& bucket: _buckets) {
            for (auto& page: bucket.pages) {
                allocator.DestroyBuffer(page.buffer);
            }
        }
        _buckets.clear();
    }

  private:
    struct Page {
        Buffer       buffer {};
        VkDeviceSize capacity = 0;
    };

    struct Bucket {
        BufferUsage  usage    = BufferUsage::None;
        MemoryUsage  memory   = MemoryUsage::GPUOnly;
        QueueSharing sharing  = QueueSharing::Exclusive;
        VkDeviceSize alignment = 0;
        ArenaRegion  region   = ArenaRegion::Persistent;
        std::deque<Page> pages {};
        size_t           current = 0;
        VkDeviceSize     bump    = 0;
    };

    template <typename T>
    [[nodiscard]] auto AllocateImpl(
        Allocator& allocator, size_t count, BufferUsage usage, MemoryUsage memUsage, VkDeviceSize minAlignment,
        QueueSharing sharing, ArenaRegion region
    ) -> std::expected<BufferSpan<T>, ErrorCode> {
        if constexpr (std::is_void_v<T>) {
            return AllocateBytes(allocator, count, usage, memUsage, minAlignment, sharing, region)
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
            return AllocateBytesImpl(allocator, count * sizeof(T), usage, memUsage, alignment, sharing, region)
                .transform([](BufferSpan<void>&& span) noexcept -> BufferSpan<T> {
                    return BufferSpan<T> {span.Page(), span.Offset(), static_cast<VkDeviceSize>(span.Size())};
                });
        }
    }

    [[nodiscard]] auto AllocateBytesImpl(
        Allocator& allocator, size_t bytes, BufferUsage usage, MemoryUsage memUsage, VkDeviceSize alignment,
        QueueSharing sharing, ArenaRegion region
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
        Bucket&            bucket             = BucketFor(usage, memUsage, sharing, effectiveAlignment, region);

        const VkDeviceSize alignedBytes = AlignUp(static_cast<VkDeviceSize>(bytes), effectiveAlignment);
        VkDeviceSize       at           = AlignUp(bucket.bump, effectiveAlignment);
        if (bucket.pages.empty() || at + alignedBytes > bucket.pages[bucket.current].capacity) {
            const VkDeviceSize pageBytes = std::max(kDefaultPageBytes, AlignUp(alignedBytes, VkDeviceSize {256}));
            auto               created   = Buffer::Create(allocator, pageBytes, usage, memUsage, effectiveAlignment, sharing);
            if (!created) [[unlikely]] {
                return std::unexpected(created.error());
            }
            bucket.pages.push_back(Page {std::move(*created), pageBytes});
            bucket.current = bucket.pages.size() - 1;
            bucket.bump    = 0;
            at             = 0;
        }

        BufferSpan<void> span {&bucket.pages[bucket.current].buffer, at, static_cast<VkDeviceSize>(bytes)};
        bucket.bump = at + alignedBytes;
        return span;
    }

    [[nodiscard]] auto BucketFor(
        BufferUsage usage, MemoryUsage memUsage, QueueSharing sharing, VkDeviceSize alignment, ArenaRegion region
    ) -> Bucket& {
        for (auto& bucket: _buckets) {
            if (bucket.usage == usage && bucket.memory == memUsage && bucket.sharing == sharing && bucket.alignment == alignment &&
                bucket.region == region) {
                return bucket;
            }
        }
        _buckets.push_back(Bucket {
            .usage = usage, .memory = memUsage, .sharing = sharing, .alignment = alignment, .region = region
        });
        return _buckets.back();
    }

    [[nodiscard]] static constexpr auto AlignUp(VkDeviceSize value, VkDeviceSize alignment) noexcept -> VkDeviceSize {
        return (value + alignment - 1) / alignment * alignment;
    }

    std::deque<Bucket> _buckets {};
};

} // namespace ZHLN::Vk
