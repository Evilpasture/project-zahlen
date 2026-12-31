// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Vulkan/Header.hpp"

#include <Zahlen/Core/EnumFlags.hpp>
#include <Threading/Mutex.hpp>
#include <Core/ErrorCode.hpp>
#include <array>
#include <concepts>
#include <cstddef>
#include <limits>
#include <optional>
#include <span>
#include <type_traits>
#include <utility>

#include "Vulkan/Memory/ImageView.hpp"
#include "Vulkan/Core/ExecutableCommands.hpp"
#include "Vulkan/Core/Queue.hpp"
#include "Vulkan/Execution/Barriers.hpp"
#include "Vulkan/Execution/RenderQueue.hpp"
#include "Vulkan/Memory/BufferSlice.hpp"
#include "Vulkan/Core/FrameConfig.hpp"

struct VmaAllocator_T;
struct VmaAllocation_T;
using VmaAllocator  = struct VmaAllocator_T*;
using VmaAllocation = struct VmaAllocation_T*;

namespace ZHLN::Vk {

class Context;

template <typename T>
class TypedBuffer;

using Buffer = TypedBuffer<void>;

class Image;
class AttachmentView;
class GPUAddressTracker;

struct DeferredDeletionEntry {
    enum class Type : uint8_t { Buffer, Image, AttachmentView, AccelerationStructure, Pipeline };
    Type          type;
    VmaAllocation allocation = nullptr;
    VkDevice      device     = VK_NULL_HANDLE;
    union {
        VkBuffer                   buffer;
        VkImage                    image;
        VkImageView                imageView;
        VkAccelerationStructureKHR accelerationStructure;
        VkPipeline                 pipeline;
    };
};

class Allocator;

class DeletionQueue {
  public:
    DeletionQueue() = default;
    ~DeletionQueue();

    DeletionQueue(const DeletionQueue&)            = delete;
    DeletionQueue& operator=(const DeletionQueue&) = delete;

    void Init(Allocator& allocator) noexcept {
        _allocator = &allocator;
    }

    template <typename T>
    void Enqueue(TypedBuffer<T>&& buffer) noexcept;
    void Enqueue(Image&& image) noexcept;

    void EnqueueAttachmentView(VkDevice device, AttachmentView&& view) noexcept;
    void EnqueueAccelerationStructure(VkDevice device, AccelerationStructure&& handle) noexcept;
    void EnqueuePipeline(VkDevice device, VkPipeline pipeline) noexcept;

    void BeginFrame(uint32_t frameIndex) noexcept;

    void Drain() noexcept;

  private:
    void CleanupQueue(std::span<const DeferredDeletionEntry> queue) noexcept;

    Allocator* _allocator = nullptr;

    ZHLN::Mutex                                                     _mutex {};
    std::array<std::vector<DeferredDeletionEntry>, kFramesInFlight> _queues {};
    uint32_t                                                        _currentFrameIndex = 0;
};

class Allocator {
  public:
    Allocator() = default;
    ~Allocator() noexcept;

    Allocator(const Allocator&)                    = delete;
    auto operator=(const Allocator&) -> Allocator& = delete;

    Allocator(Allocator&& other) noexcept;
    auto operator=(Allocator&& other) noexcept -> Allocator&;

    [[nodiscard]] auto Init(VkInstance instance, VkPhysicalDevice physical, VkDevice device) noexcept -> std::expected<void, ErrorCode>;
    [[nodiscard]] auto Init(const Context& ctx) noexcept -> std::expected<void, ErrorCode>;

    template <typename T>
    void DestroyBuffer(TypedBuffer<T>& buffer) const noexcept;
    void DestroyImage(Image& image) const noexcept;
    void DetachAddressTracker() noexcept {
        _addressTracker = nullptr;
    }

    [[nodiscard]] auto SharingFamilies() const noexcept -> std::span<const uint32_t> {
        return {_sharingFamilies.data(), _sharingFamilyCount};
    }

    [[nodiscard]] auto Valid() const noexcept -> bool {
        return _handle != nullptr;
    }
    explicit operator bool() const noexcept {
        return Valid();
    }

  private:
    template <typename>
    friend class TypedBuffer;
    friend class Image;
    friend class StagingRingBuffer;
    friend class DeletionQueue;

    [[nodiscard]] auto Handle() const noexcept -> VmaAllocator {
        return _handle;
    }

    template <typename T>
    static void DestroyBuffer(VmaAllocator allocator, TypedBuffer<T>& buffer) noexcept;

    static void DestroyReleased(VmaAllocator allocator, VkBuffer buffer, VmaAllocation allocation) noexcept;

    static void DestroyImage(VmaAllocator allocator, Image& image) noexcept;

    VmaAllocator       _handle         = nullptr;
    GPUAddressTracker* _addressTracker = nullptr;
    VkDevice           _device         = VK_NULL_HANDLE;

    std::array<uint32_t, 3> _sharingFamilies {};
    uint32_t                _sharingFamilyCount = 0;
};

enum class MemoryUsage : uint8_t {
    GPUOnly,
    CPUOnly,
    CPUToGPU,
    GPUToCPU,
};

// NOLINTNEXTLINE(performance-enum-size)
enum class BufferUsage : VkBufferUsageFlags {
    None                            = 0,
    TransferSrc                     = VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
    TransferDst                     = VK_BUFFER_USAGE_TRANSFER_DST_BIT,
    Uniform                         = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
    Storage                         = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
    Index                           = VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
    Vertex                          = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
    Indirect                        = VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT,
    ShaderDeviceAddress             = VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
    AccelerationStructureStorage    = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR,
    AccelerationStructureBuildInput = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR,
    DescriptorHeap                  = VK_BUFFER_USAGE_DESCRIPTOR_HEAP_BIT_EXT,
};

// NOLINTNEXTLINE(performance-enum-size)
enum class ImageUsage : VkImageUsageFlags {
    None                   = 0,
    TransferSrc            = VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
    TransferDst            = VK_IMAGE_USAGE_TRANSFER_DST_BIT,
    Sampled                = VK_IMAGE_USAGE_SAMPLED_BIT,
    Storage                = VK_IMAGE_USAGE_STORAGE_BIT,
    ColorAttachment        = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
    DepthStencilAttachment = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
    TransientAttachment    = VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT,
    InputAttachment        = VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT,
};

enum class ImageDimension : uint8_t {
    Texture2D,
    Texture3D,
};

struct ImageConfig {
    ImageDimension          dimension = ImageDimension::Texture2D;
    VkFormat                format = VK_FORMAT_UNDEFINED;
    VkExtent3D              extent {};
    uint32_t                mipLevels = 1;
    uint32_t                arrayLayers = 1;
    VkSampleCountFlagBits   samples = VK_SAMPLE_COUNT_1_BIT;
    VkImageTiling           tiling = VK_IMAGE_TILING_OPTIMAL;
    ImageUsage              usage = ImageUsage::None;
    MemoryUsage             memory = MemoryUsage::GPUOnly;
    bool                    cubeCompatible = false;

    [[nodiscard]] static constexpr auto Texture2D(
        VkExtent2D extent, VkFormat format, ImageUsage usage, uint32_t mipLevels = 1, uint32_t arrayLayers = 1
    ) noexcept -> ImageConfig {
        return {
            .dimension = ImageDimension::Texture2D,
            .format = format,
            .extent = {extent.width, extent.height, 1},
            .mipLevels = mipLevels,
            .arrayLayers = arrayLayers,
            .usage = usage,
        };
    }

    [[nodiscard]] static constexpr auto Texture3D(VkExtent3D extent, VkFormat format, ImageUsage usage, uint32_t mipLevels = 1) noexcept
        -> ImageConfig {
        return {
            .dimension = ImageDimension::Texture3D,
            .format = format,
            .extent = extent,
            .mipLevels = mipLevels,
            .arrayLayers = 1,
            .usage = usage,
        };
    }

    [[nodiscard]] static constexpr auto Cube(
        uint32_t size, VkFormat format, ImageUsage usage, uint32_t mipLevels = 1, uint32_t cubeCount = 1
    ) noexcept -> ImageConfig {
        return {
            .dimension = ImageDimension::Texture2D,
            .format = format,
            .extent = {size, size, 1},
            .mipLevels = mipLevels,
            .arrayLayers = cubeCount * 6,
            .usage = usage,
            .cubeCompatible = true,
        };
    }
};

[[nodiscard]] constexpr auto ToVk(BufferUsage usage) noexcept -> VkBufferUsageFlags {
    return std::to_underlying(usage);
}
[[nodiscard]] constexpr auto ToVk(ImageUsage usage) noexcept -> VkImageUsageFlags {
    return std::to_underlying(usage);
}

} // namespace ZHLN::Vk

namespace ZHLN {
template <>
inline constexpr bool EnableEnumFlags<Vk::BufferUsage> = true;
template <>
inline constexpr bool EnableEnumFlags<Vk::ImageUsage> = true;
} // namespace ZHLN

namespace ZHLN::Vk {

using ZHLN::HasAnyFlags;
using ZHLN::HasFlag;
using ZHLN::operator|;
using ZHLN::operator&;
using ZHLN::operator^;
using ZHLN::operator~;
using ZHLN::operator|=;
using ZHLN::operator&=;
using ZHLN::operator^=;

enum class BufferCreationError : uint8_t {
    OutOfHostMemory        ZHLN_ANNOTATION(ZHLN::Description<"Out of host memory"> {}) = 1,
    OutOfDeviceMemory      ZHLN_ANNOTATION(ZHLN::Description<"Out of device memory"> {}),
    InvalidCaptureAddress  ZHLN_ANNOTATION(ZHLN::Description<"Invalid capture address"> {}),
    VulkanSubsystemFailure ZHLN_ANNOTATION(ZHLN::Description<"Vulkan subsystem failure"> {}),
    EmptyBuffer            ZHLN_ANNOTATION(ZHLN::Description<"Buffer was asked for zero elements"> {}),
    ElementCountOverflow   ZHLN_ANNOTATION(ZHLN::Description<"Buffer element count overflows the byte size it would need"> {}),
};

enum class QueueSharing : uint8_t {
    Exclusive,
    AnyQueue,
};

/// Untyped buffer: bytes and the address the device sees them at.
template <>
class TypedBuffer<void> {
  public:
    TypedBuffer()           = default;
    ~TypedBuffer() noexcept = default;

    TypedBuffer(const TypedBuffer&)                    = delete;
    auto operator=(const TypedBuffer&) -> TypedBuffer& = delete;

    TypedBuffer(TypedBuffer&& other) noexcept;
    auto operator=(TypedBuffer&& other) noexcept -> TypedBuffer&;

    [[nodiscard]] static auto Create(
        Allocator& allocator, size_t size, BufferUsage usage, MemoryUsage memUsage, QueueSharing sharing = QueueSharing::Exclusive
    ) noexcept -> std::expected<Buffer, ErrorCode>;

    [[nodiscard]] static auto Create(
        Allocator& allocator, size_t size, BufferUsage usage, MemoryUsage memUsage, VkDeviceSize minAlignment,
        QueueSharing sharing = QueueSharing::Exclusive
    ) noexcept -> std::expected<Buffer, ErrorCode>;

    [[nodiscard]] static auto Create(
        Allocator&                allocator,
        size_t                    size,
        BufferUsage               usage,
        MemoryUsage               memUsage,
        VkDeviceSize              minAlignment,
        VkSharingMode             sharingMode,
        std::span<const uint32_t> queueFamilyIndices
    ) noexcept -> std::expected<Buffer, ErrorCode>;

    void Flush(Allocator& allocator, VkDeviceSize offset = 0, VkDeviceSize size = VK_WHOLE_SIZE) noexcept;

    void SyncForComputeRead(VkCommandBuffer cmd) const noexcept;           // compute write -> compute read
    void SyncForComputeReadWrite(VkCommandBuffer cmd) const noexcept;      // transfer write -> compute read/write
    void SyncForIndirectRead(VkCommandBuffer cmd) const noexcept;          // compute write -> indirect draw/dispatch read
    void SyncComputeForTransferWrite(VkCommandBuffer cmd) const noexcept;  // compute read/write -> transfer write
    void SyncIndirectForTransferWrite(VkCommandBuffer cmd) const noexcept; // indirect consumption -> transfer write
    void SyncCopyWriteToWrite(VkCommandBuffer cmd, VkDeviceSize offset, VkDeviceSize size) const noexcept; // serialize overlapping staged copy writes

    // Barrier values for callers batching adjacent syncs into one submission.
    [[nodiscard]] auto BarrierForComputeRead() const noexcept -> BufferBarrier;
    [[nodiscard]] auto BarrierForComputeReadWrite() const noexcept -> BufferBarrier;
    [[nodiscard]] auto BarrierForIndirectRead() const noexcept -> BufferBarrier;
    [[nodiscard]] auto BarrierComputeForTransferWrite() const noexcept -> BufferBarrier;
    [[nodiscard]] auto BarrierIndirectForTransferWrite() const noexcept -> BufferBarrier;
    [[nodiscard]] auto BarrierCopyWriteToWrite(VkDeviceSize offset, VkDeviceSize size) const noexcept -> BufferBarrier;

    struct MappedRegion {
        MappedRegion() = default;
        ~MappedRegion() noexcept;

        MappedRegion(const MappedRegion&)                    = delete;
        auto operator=(const MappedRegion&) -> MappedRegion& = delete;

        MappedRegion(MappedRegion&& other) noexcept;
        auto operator=(MappedRegion&& other) noexcept -> MappedRegion&;

        [[nodiscard]] auto Data() const noexcept -> void* {
            return _ptr;
        }

        [[nodiscard]] auto Size() const noexcept -> size_t {
            return _size;
        }
        template <typename T>
        [[nodiscard]] auto cast() const noexcept -> T* {
            return static_cast<T*>(_ptr);
        }

        template <typename T>
        [[nodiscard]] auto AsSpan(size_t count = 0) const noexcept -> std::span<T> {
            const size_t available = _size / sizeof(T);
            return std::span<T>(static_cast<T*>(_ptr), count == 0 ? available : std::min(count, available));
        }

      private:
        template <typename>
        friend class TypedBuffer;

        MappedRegion(Allocator& alloc, VmaAllocation allocation, void* ptr, size_t size) noexcept;
        void          Cleanup() noexcept;
        void*         _ptr        = nullptr;
        size_t        _size       = 0;
        VmaAllocator  _allocator  = nullptr;
        VmaAllocation _allocation = nullptr;
    };

    [[nodiscard]] auto Map(Allocator& allocator) noexcept -> std::expected<MappedRegion, ErrorCode>;

    /// Subrange of Map(). Destruction flushes the whole allocation: an extra flush is
    /// harmless, a missing flush of our own bytes is not.
    [[nodiscard]] auto MapRange(Allocator& allocatorRef, VkDeviceSize offset, VkDeviceSize size) noexcept
        -> std::expected<MappedRegion, ErrorCode>;
    [[nodiscard]] auto Handle() const noexcept -> VkBuffer {
        return _handle;
    }
    [[nodiscard]] auto Size() const noexcept -> size_t {
        return _requestedSize;
    }
    /// Device address captured at creation; zero unless created with BufferUsage::ShaderDeviceAddress.
    [[nodiscard]] auto Address() const noexcept -> DeviceAddress<> {
        return DeviceAddress<> {_address};
    }
    [[nodiscard]] auto Valid() const noexcept -> bool {
        return _handle != VK_NULL_HANDLE;
    }
    explicit operator bool() const noexcept {
        return Valid();
    }

    [[nodiscard]] auto Release() noexcept -> std::pair<VkBuffer, VmaAllocation>;

  private:
    VkBuffer        _handle        = VK_NULL_HANDLE;
    VmaAllocation   _allocation    = nullptr;
    void*           _mappedData    = nullptr;
    VkDeviceSize    _requestedSize = 0;
    VkDeviceAddress _address       = 0;
};


template <typename T = uint32_t, NamesBuffer BufferT>
void FillBuffer(VkCommandBuffer cmd, const BufferT& buffer, VkDeviceSize offset = 0, T data = 0) {
    static_assert(sizeof(T) % 4 == 0, "Type must be 4-byte aligned for vkCmdFillBuffer");

    vkCmdFillBuffer(cmd, buffer.Handle(), offset, VK_WHOLE_SIZE, *reinterpret_cast<const uint32_t*>(&data));
}

template <typename T>
class MappedRegion {
  public:
    MappedRegion() = default;

    MappedRegion(Buffer::MappedRegion&& region, size_t count) noexcept: _region(std::move(region)), _count(count) {
    }

    MappedRegion(const MappedRegion&)                    = delete;
    auto operator=(const MappedRegion&) -> MappedRegion& = delete;

    MappedRegion(MappedRegion&&) noexcept                    = default;
    auto operator=(MappedRegion&&) noexcept -> MappedRegion& = default;

    [[nodiscard]] auto Data() const noexcept -> T* {
        return static_cast<T*>(_region.Data());
    }
    [[nodiscard]] auto Count() const noexcept -> size_t {
        return _count;
    }
    [[nodiscard]] auto Size() const noexcept -> size_t {
        return _count * sizeof(T);
    }
    [[nodiscard]] auto Span() const noexcept -> std::span<T> {
        return std::span<T> {Data(), _count};
    }
    [[nodiscard]] auto operator[](size_t index) const noexcept -> T& {
        return Data()[index];
    }
    operator std::span<T>() const noexcept {
        return Span();
    }
    [[nodiscard]] auto begin() const noexcept -> T* {
        return Data();
    }
    [[nodiscard]] auto end() const noexcept -> T* {
        return Data() + _count;
    }

  private:
    Buffer::MappedRegion       _region;
    size_t                     _count = 0;
};

template <typename T>
class TypedBuffer {
  public:
    using ValueType    = T;
    using MappedRegion = ::ZHLN::Vk::MappedRegion<T>;

    static constexpr size_t kElementSize = sizeof(T);

    TypedBuffer()           = default;
    ~TypedBuffer() noexcept = default;

    TypedBuffer(const TypedBuffer&)                    = delete;
    auto operator=(const TypedBuffer&) -> TypedBuffer& = delete;

    TypedBuffer(TypedBuffer&& other) noexcept                    = default;
    auto operator=(TypedBuffer&& other) noexcept -> TypedBuffer& = default;

    [[nodiscard]] static auto Create(
        Allocator& allocator, size_t count, BufferUsage usage, MemoryUsage memUsage, QueueSharing sharing = QueueSharing::Exclusive
    ) noexcept -> std::expected<TypedBuffer, ErrorCode>;
    [[nodiscard]] static auto Create(
        Allocator& allocator, size_t count, BufferUsage usage, MemoryUsage memUsage, VkDeviceSize minAlignment,
        QueueSharing sharing = QueueSharing::Exclusive
    ) noexcept -> std::expected<TypedBuffer, ErrorCode>;

    [[nodiscard]] static auto Mapped(
        Allocator& allocator, size_t count, BufferUsage usage, QueueSharing sharing = QueueSharing::Exclusive
    ) noexcept -> std::expected<TypedBuffer, ErrorCode>;

    /// GPU-filled, no staging. vkCmdFillBuffer writes whole 4-byte words: T must be 4-byte aligned (asserted).
    template <typename RingT>
    [[nodiscard]] static auto Zero(
        Allocator& allocator, RingT& cmdRing, size_t count, BufferUsage usage, QueueSharing sharing = QueueSharing::Exclusive
    ) noexcept -> std::expected<TypedBuffer, ErrorCode>;

    [[nodiscard]] auto Handle() const noexcept -> VkBuffer {
        return _buffer.Handle();
    }
    [[nodiscard]] auto Size() const noexcept -> size_t {
        return _buffer.Size();
    }
    [[nodiscard]] auto Count() const noexcept -> size_t {
        return _buffer.Size() / sizeof(T);
    }
    [[nodiscard]] auto Valid() const noexcept -> bool {
        return _buffer.Valid();
    }
    explicit operator bool() const noexcept {
        return _buffer.Valid();
    }
    [[nodiscard]] auto Address() const noexcept -> DeviceAddress<T> {
        return DeviceAddress<T> {_buffer.Address().Get()};
    }

    [[nodiscard]] auto Map(Allocator& allocator) noexcept -> std::expected<MappedRegion, ErrorCode> {
        auto region = _buffer.Map(allocator);
        if (!region) [[unlikely]] {
            return std::unexpected(region.error());
        }
        return MappedRegion {std::move(*region), Count()};
    }
    void Flush(Allocator& allocator, VkDeviceSize offset = 0, VkDeviceSize size = VK_WHOLE_SIZE) noexcept {
        _buffer.Flush(allocator, offset, size);
    }

    void SyncForComputeRead(VkCommandBuffer cmd) const noexcept {
        _buffer.SyncForComputeRead(cmd);
    }
    void SyncForComputeReadWrite(VkCommandBuffer cmd) const noexcept {
        _buffer.SyncForComputeReadWrite(cmd);
    }
    void SyncForIndirectRead(VkCommandBuffer cmd) const noexcept {
        _buffer.SyncForIndirectRead(cmd);
    }
    void SyncComputeForTransferWrite(VkCommandBuffer cmd) const noexcept {
        _buffer.SyncComputeForTransferWrite(cmd);
    }
    void SyncIndirectForTransferWrite(VkCommandBuffer cmd) const noexcept {
        _buffer.SyncIndirectForTransferWrite(cmd);
    }
    void SyncCopyWriteToWrite(VkCommandBuffer cmd, VkDeviceSize offset, VkDeviceSize size) const noexcept {
        _buffer.SyncCopyWriteToWrite(cmd, offset, size);
    }

    [[nodiscard]] auto BarrierForComputeRead() const noexcept -> BufferBarrier {
        return _buffer.BarrierForComputeRead();
    }
    [[nodiscard]] auto BarrierForComputeReadWrite() const noexcept -> BufferBarrier {
        return _buffer.BarrierForComputeReadWrite();
    }
    [[nodiscard]] auto BarrierForIndirectRead() const noexcept -> BufferBarrier {
        return _buffer.BarrierForIndirectRead();
    }
    [[nodiscard]] auto BarrierComputeForTransferWrite() const noexcept -> BufferBarrier {
        return _buffer.BarrierComputeForTransferWrite();
    }
    [[nodiscard]] auto BarrierIndirectForTransferWrite() const noexcept -> BufferBarrier {
        return _buffer.BarrierIndirectForTransferWrite();
    }
    [[nodiscard]] auto BarrierCopyWriteToWrite(VkDeviceSize offset, VkDeviceSize size) const noexcept -> BufferBarrier {
        return _buffer.BarrierCopyWriteToWrite(offset, size);
    }

    [[nodiscard]] auto Release() noexcept -> std::pair<VkBuffer, VmaAllocation> {
        return _buffer.Release();
    }

    [[nodiscard]] auto Untyped() const noexcept -> const Buffer& {
        return _buffer;
    }

  private:
    explicit TypedBuffer(Buffer&& buffer) noexcept: _buffer(std::move(buffer)) {
    }

    [[nodiscard]] static auto ByteSize(size_t count) noexcept -> std::optional<size_t> {
        if (count == 0 || count > std::numeric_limits<size_t>::max() / sizeof(T)) {
            return std::nullopt;
        }
        return count * sizeof(T);
    }

    Buffer _buffer;
};

template <typename T>
auto TypedBuffer<T>::Create(Allocator& allocator, size_t count, BufferUsage usage, MemoryUsage memUsage, QueueSharing sharing) noexcept
    -> std::expected<TypedBuffer, ErrorCode> {
    return Create(allocator, count, usage, memUsage, 0, sharing);
}

template <typename T>
auto TypedBuffer<
    T>::Create(Allocator& allocator, size_t count, BufferUsage usage, MemoryUsage memUsage, VkDeviceSize minAlignment, QueueSharing sharing) noexcept
    -> std::expected<TypedBuffer, ErrorCode> {
    if (count == 0) {
        return std::unexpected(BufferCreationError::EmptyBuffer);
    }
    const auto bytes = ByteSize(count);
    if (!bytes) [[unlikely]] {
        return std::unexpected(BufferCreationError::ElementCountOverflow);
    }

    return Buffer::Create(allocator, *bytes, usage, memUsage, minAlignment, sharing).transform([](Buffer&& buffer) -> TypedBuffer {
        return TypedBuffer {std::move(buffer)};
    });
}

template <typename T>
auto TypedBuffer<T>::Mapped(Allocator& allocator, size_t count, BufferUsage usage, QueueSharing sharing) noexcept -> std::expected<TypedBuffer, ErrorCode> {
    return Create(allocator, count, usage, MemoryUsage::CPUToGPU, 0, sharing);
}

template <typename T>
template <typename RingT>
auto TypedBuffer<T>::Zero(Allocator& allocator, RingT& cmdRing, size_t count, BufferUsage usage, QueueSharing sharing) noexcept
    -> std::expected<TypedBuffer, ErrorCode> {
    static_assert(sizeof(T) % 4 == 0, "vkCmdFillBuffer clears whole 4-byte words, so a zeroed buffer's element size must be a multiple of 4");
    using enum BufferUsage;

    auto created = Create(allocator, count, usage | TransferDst, MemoryUsage::GPUOnly, 0, sharing);
    if (!created) [[unlikely]] {
        return std::unexpected(created.error());
    }

    // No barrier after the fill: on transfer-only queues COMPUTE_SHADER_BIT here is
    // VUID-vkCmdPipelineBarrier2-dstStageMask-09674; ExecuteImmediate already waited on the ring.
    auto cleared = ExecuteImmediate(cmdRing, [&](VkCommandBuffer cmd) -> void { FillBuffer(cmd, *created); });
    if (!cleared) [[unlikely]] {
        // TypedBuffer does not destroy on destruction: hand back any buffer that never reached an owner.
        allocator.DestroyBuffer(*created);
        return std::unexpected(cleared.error());
    }
    return std::move(*created);
}

template <typename T>
void DeletionQueue::Enqueue(TypedBuffer<T>&& buffer) noexcept {
    if (!buffer.Valid()) {
        return;
    }

    const auto [handle, allocation] = buffer.Release();

    Lock(_mutex, [&] {
        _queues[_currentFrameIndex].push_back(
            DeferredDeletionEntry {.type = DeferredDeletionEntry::Type::Buffer, .allocation = allocation, .device = VK_NULL_HANDLE, .buffer = handle}
        );
    });
}

template <typename T>
void Allocator::DestroyBuffer(TypedBuffer<T>& buffer) const noexcept {
    DestroyBuffer(_handle, buffer);
}

template <typename T>
void Allocator::DestroyBuffer(VmaAllocator allocator, TypedBuffer<T>& buffer) noexcept {
    if (!buffer.Valid()) {
        return;
    }
    const auto [handle, allocation] = buffer.Release();
    DestroyReleased(allocator, handle, allocation);
}

[[nodiscard]] auto UploadToBuffer(Allocator& allocator, VkCommandBuffer cmd, Buffer& dst, const void* data, size_t size) noexcept -> Buffer;

class Image {
  public:
    Image()                                = default;
    ~Image() noexcept                      = default;
    Image(const Image&)                    = delete;
    auto operator=(const Image&) -> Image& = delete;
    Image(Image&& other) noexcept;
    auto operator=(Image&& other) noexcept -> Image&;

    [[nodiscard]] static auto Create(Allocator& allocator, ImageConfig config) noexcept -> std::expected<Image, ErrorCode>;

    [[nodiscard]] constexpr auto View(
        VkImageAspectFlags aspect = VK_IMAGE_ASPECT_NONE,
        uint32_t           baseMip = 0,
        uint32_t           mipCount = VK_REMAINING_MIP_LEVELS,
        uint32_t           baseLayer = 0,
        uint32_t           layerCount = VK_REMAINING_ARRAY_LAYERS,
        VkImageViewType    viewType = VK_IMAGE_VIEW_TYPE_MAX_ENUM
    ) const noexcept -> ImageView {
        const uint32_t mipsAvailable   = baseMip < _config.mipLevels ? _config.mipLevels - baseMip : 0;
        const uint32_t layersAvailable = baseLayer < _config.arrayLayers ? _config.arrayLayers - baseLayer : 0;
        const uint32_t levels          = mipCount == VK_REMAINING_MIP_LEVELS ? mipsAvailable : (mipCount < mipsAvailable ? mipCount : mipsAvailable);
        const uint32_t layers          = layerCount == VK_REMAINING_ARRAY_LAYERS ? layersAvailable : (layerCount < layersAvailable ? layerCount : layersAvailable);

        const VkImageAspectFlags effectiveAspect = aspect != VK_IMAGE_ASPECT_NONE ? aspect : GetFormatAspect(_config.format);

        if (viewType == VK_IMAGE_VIEW_TYPE_MAX_ENUM) {
            if (_config.dimension == ImageDimension::Texture3D) {
                viewType = VK_IMAGE_VIEW_TYPE_3D;
            } else if (_config.cubeCompatible && layers == 6) {
                viewType = VK_IMAGE_VIEW_TYPE_CUBE;
            } else if (_config.cubeCompatible && layers > 6 && layers % 6 == 0) {
                viewType = VK_IMAGE_VIEW_TYPE_CUBE_ARRAY;
            } else if (layers > 1) {
                viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
            } else {
                viewType = VK_IMAGE_VIEW_TYPE_2D;
            }
        }

        return ImageView {
            _handle,
            _config.format,
            effectiveAspect,
            static_cast<uint8_t>(baseMip),
            static_cast<uint8_t>(levels),
            static_cast<uint16_t>(baseLayer),
            static_cast<uint16_t>(layers),
            viewType,
        };
    }

    [[nodiscard]] auto CreateAttachmentView(
        VkDevice           device,
        VkImageAspectFlags aspect = VK_IMAGE_ASPECT_NONE,
        uint32_t           baseMip = 0,
        uint32_t           mipCount = VK_REMAINING_MIP_LEVELS,
        uint32_t           baseLayer = 0,
        uint32_t           layerCount = VK_REMAINING_ARRAY_LAYERS,
        VkImageViewType    viewType = VK_IMAGE_VIEW_TYPE_MAX_ENUM
    ) const -> std::expected<AttachmentView, ErrorCode>;

    [[nodiscard]] auto Format() const noexcept -> VkFormat {
        return _config.format;
    }
    [[nodiscard]] auto Extent() const noexcept -> VkExtent3D {
        return _config.extent;
    }
    [[nodiscard]] auto Config() const noexcept -> const ImageConfig& {
        return _config;
    }

    [[nodiscard]] auto Valid() const noexcept -> bool {
        return _handle != VK_NULL_HANDLE;
    }
    explicit operator bool() const noexcept {
        return Valid();
    }
    [[nodiscard]] auto Handle() const noexcept -> VkImage {
        return _handle;
    }
    [[nodiscard]] auto Release() noexcept -> std::pair<VkImage, VmaAllocation>;

  private:
    VkImage       _handle     = VK_NULL_HANDLE;
    VmaAllocation _allocation = nullptr;
    ImageConfig   _config {};
};

inline void CopyBuffer(VkCommandBuffer cmd, VkBuffer src, VkBuffer dst, VkDeviceSize size, VkDeviceSize srcOffset = 0, VkDeviceSize dstOffset = 0) {
    const VkBufferCopy2 region {
        .sType = VK_STRUCTURE_TYPE_BUFFER_COPY_2,
        .srcOffset = srcOffset,
        .dstOffset = dstOffset,
        .size = size,
    };
    const VkCopyBufferInfo2 copyInfo {
        .sType = VK_STRUCTURE_TYPE_COPY_BUFFER_INFO_2,
        .srcBuffer = src,
        .dstBuffer = dst,
        .regionCount = 1,
        .pRegions = &region,
    };
    vkCmdCopyBuffer2(cmd, &copyInfo);
}

template <NamesBuffer SrcT, NamesBuffer DstT>
inline void CopyBuffer(VkCommandBuffer cmd, const SrcT& src, const DstT& dst, VkDeviceSize size, VkDeviceSize srcOffset = 0, VkDeviceSize dstOffset = 0) {
    CopyBuffer(cmd, src.Handle(), dst.Handle(), size, srcOffset, dstOffset);
}

inline void CopyBuffer(VkCommandBuffer cmd, BufferSlice src, BufferSlice dst) {
    if (!src.Valid() || !dst.Valid()) {
        return;
    }
    const VkDeviceSize bytes = std::min(src.Size(), dst.Size());
    if (bytes != 0) {
        CopyBuffer(cmd, src.buffer, dst.buffer, bytes, src.offset, dst.offset);
    }
}

inline auto TypedBuffer<void>::BarrierForComputeRead() const noexcept -> BufferBarrier {
    return BufferBarrier::ComputeWriteToRead(Handle());
}

inline auto TypedBuffer<void>::BarrierForComputeReadWrite() const noexcept -> BufferBarrier {
    return BufferBarrier::TransferToCompute(Handle());
}

inline auto TypedBuffer<void>::BarrierForIndirectRead() const noexcept -> BufferBarrier {
    return BufferBarrier::ComputeToIndirect(Handle());
}

inline auto TypedBuffer<void>::BarrierComputeForTransferWrite() const noexcept -> BufferBarrier {
    return BufferBarrier::ComputeToTransfer(Handle());
}

inline auto TypedBuffer<void>::BarrierIndirectForTransferWrite() const noexcept -> BufferBarrier {
    return BufferBarrier::IndirectToTransfer(Handle());
}

inline auto TypedBuffer<void>::BarrierCopyWriteToWrite(VkDeviceSize offset, VkDeviceSize size) const noexcept -> BufferBarrier {
    return BufferBarrier::CopyWriteToWrite(Handle(), offset, size);
}

inline void TypedBuffer<void>::SyncForComputeRead(VkCommandBuffer cmd) const noexcept {
    BufferBarrier::ComputeWriteToRead(Handle()).Record(cmd);
}

inline void TypedBuffer<void>::SyncForComputeReadWrite(VkCommandBuffer cmd) const noexcept {
    BufferBarrier::TransferToCompute(Handle()).Record(cmd);
}

inline void TypedBuffer<void>::SyncForIndirectRead(VkCommandBuffer cmd) const noexcept {
    BufferBarrier::ComputeToIndirect(Handle()).Record(cmd);
}

inline void TypedBuffer<void>::SyncComputeForTransferWrite(VkCommandBuffer cmd) const noexcept {
    BufferBarrier::ComputeToTransfer(Handle()).Record(cmd);
}

inline void TypedBuffer<void>::SyncIndirectForTransferWrite(VkCommandBuffer cmd) const noexcept {
    BufferBarrier::IndirectToTransfer(Handle()).Record(cmd);
}

inline void TypedBuffer<void>::SyncCopyWriteToWrite(VkCommandBuffer cmd, VkDeviceSize offset, VkDeviceSize size) const noexcept {
    BufferBarrier::CopyWriteToWrite(Handle(), offset, size).Record(cmd);
}

class StagingRingBuffer {
  public:
    struct Allocation {
        BufferSlice slice {};
        void*       mappedData    = nullptr;
        uint64_t    timelineValue = 0;
    };

    StagingRingBuffer() = default;
    ~StagingRingBuffer() noexcept {
        Cleanup();
    }

    StagingRingBuffer(const StagingRingBuffer&)                    = delete;
    auto operator=(const StagingRingBuffer&) -> StagingRingBuffer& = delete;

    StagingRingBuffer(StagingRingBuffer&& other) noexcept;
    auto operator=(StagingRingBuffer&& other) noexcept -> StagingRingBuffer&;

    [[nodiscard]] auto Init(Allocator& allocator, VkDevice device, QueueRef queue, VkDeviceSize capacity) noexcept
        -> std::expected<void, ErrorCode>;
    void Cleanup(bool drainDevice = true) noexcept;

    [[nodiscard]] auto Allocate(VkDeviceSize size, VkDeviceSize alignment = 4) noexcept -> std::expected<Allocation, ErrorCode>;
    template <SubmittableQueueTag Tag>
    [[nodiscard]] auto Submit(Queue<Tag> queue, ExecutableCommands<Tag> cmds) noexcept -> std::expected<uint64_t, ErrorCode> {
        if (queue.Family() != _queue.Family()) [[unlikely]] {
            return std::unexpected(CommandRingError::QueueFamilyMismatch);
        }
        const uint64_t        nextValue  = _timelineValue + 1;
        const SemaphoreSubmit signalInfo = SemaphoreSubmit::Timeline(_timelineSemaphore.Get(), nextValue, VK_PIPELINE_STAGE_2_COPY_BIT);
        if (auto res = queue.Submit(std::move(cmds), {}, std::span<const SemaphoreSubmit> {&signalInfo, 1}); !res) [[unlikely]] {
            return std::unexpected(res.error());
        }

        _timelineValue = nextValue;
        for (auto& alloc: _activeAllocations) {
            if (alloc.timelineValue == 0) {
                alloc.timelineValue = _timelineValue;
            }
        }
        return _timelineValue;
    }
    void               Recycle() noexcept;

    void RetirePool(VkCommandPool pool, uint64_t timelineValue) noexcept;

    [[nodiscard]] auto GetSemaphore() const noexcept -> VkSemaphore {
        return _timelineSemaphore.Get();
    }
    [[nodiscard]] auto GetCurrentValue() const noexcept -> uint64_t {
        return _timelineValue;
    }
    [[nodiscard]] auto Capacity() const noexcept -> VkDeviceSize {
        return _capacity;
    }
    [[nodiscard]] auto GetQueueFamily() const noexcept -> uint32_t {
        return _queue.Family();
    }
    [[nodiscard]] auto Valid() const noexcept -> bool {
        return _timelineSemaphore.Valid();
    }

  private:
    Allocator* _allocator   = nullptr;
    VkDevice   _device      = VK_NULL_HANDLE;
    QueueRef   _queue {};

    Buffer                     _stagingBuffer;
    Buffer::MappedRegion       _mappedRegion;
    void*                      _mappedPtr = nullptr;
    VkDeviceSize               _capacity  = 0;

    VkDeviceSize _head = 0;
    VkDeviceSize _tail = 0;

    Semaphore _timelineSemaphore;
    uint64_t  _timelineValue = 0;

    struct ActiveAllocation {
        VkDeviceSize offset;
        VkDeviceSize size;
        uint64_t     timelineValue;
    };
    std::vector<ActiveAllocation> _activeAllocations;

    struct RetiredPool {
        VkCommandPool pool;
        uint64_t      timelineValue;
    };
    std::vector<RetiredPool> _retiredPools;
};

inline void CopyRingBuffer(VkCommandBuffer cmd, StagingRingBuffer::Allocation stagingAlloc, const Vk::Buffer& buffer) {
    CopyBuffer(cmd, stagingAlloc.slice, BufferSlice {buffer});
}

} // namespace ZHLN::Vk
