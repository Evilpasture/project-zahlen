// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Vulkan/Header.hpp"

#include <Zahlen/Core/EnumFlags.hpp>
#include <Threading/Mutex.hpp>
#include <Core/ErrorCode.hpp>
#include <span>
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
class Buffer;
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

    void Enqueue(Buffer&& buffer) noexcept;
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

    void DestroyBuffer(Buffer& buffer) const noexcept;
    void DestroyImage(Image& image) const noexcept;
    void DetachAddressTracker() noexcept {
        _addressTracker = nullptr;
    }

    [[nodiscard]] auto Valid() const noexcept -> bool {
        return _handle != nullptr;
    }
    explicit operator bool() const noexcept {
        return Valid();
    }

  private:
    friend class Buffer;
    friend class Image;
    friend class StagingRingBuffer;
    friend class DeletionQueue;

    [[nodiscard]] auto Handle() const noexcept -> VmaAllocator {
        return _handle;
    }

    static void DestroyBuffer(VmaAllocator allocator, Buffer& buffer) noexcept;
    static void DestroyImage(VmaAllocator allocator, Image& image) noexcept;

    VmaAllocator       _handle         = nullptr;
    GPUAddressTracker* _addressTracker = nullptr;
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

class Buffer {
  public:
    Buffer()           = default;
    ~Buffer() noexcept = default;

    Buffer(const Buffer&)                    = delete;
    auto operator=(const Buffer&) -> Buffer& = delete;

    Buffer(Buffer&& other) noexcept;
    auto operator=(Buffer&& other) noexcept -> Buffer&;

    [[nodiscard]] static auto Create(Allocator& allocator, size_t size, BufferUsage usage, MemoryUsage memUsage) noexcept -> std::expected<Buffer, ErrorCode>;

    [[nodiscard]] static auto Create(Allocator& allocator, size_t size, BufferUsage usage, MemoryUsage memUsage, VkDeviceSize minAlignment) noexcept
        -> std::expected<Buffer, ErrorCode>;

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

    // Synchronization verbs: a buffer states what consumes it next and records
    // its own barrier, instead of every call site assembling stage/access flags
    // for a buffer it merely wrote or read. Each verb is the BufferBarrier
    // factory of the same transition, named for the hazard it resolves.
    void SyncForComputeRead(VkCommandBuffer cmd) const noexcept;           // compute write -> compute read
    void SyncForComputeReadWrite(VkCommandBuffer cmd) const noexcept;      // transfer write -> compute read/write
    void SyncForIndirectRead(VkCommandBuffer cmd) const noexcept;          // compute write -> indirect draw/dispatch read
    void SyncComputeForTransferWrite(VkCommandBuffer cmd) const noexcept;  // compute read/write -> transfer write
    void SyncIndirectForTransferWrite(VkCommandBuffer cmd) const noexcept; // indirect consumption -> transfer write
    void SyncCopyWriteToWrite(VkCommandBuffer cmd, VkDeviceSize offset, VkDeviceSize size) const noexcept; // serialize overlapping staged copy writes

    // The same hazards as barrier values, for BufferBarrier::Record(cmd, span):
    // adjacent syncs on one command buffer should reach the driver as one
    // barrier submission, not one vkCmdPipelineBarrier2 per buffer.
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
        friend class Buffer;
        MappedRegion(Allocator& alloc, VmaAllocation allocation, void* ptr, size_t size) noexcept;
        void          Cleanup() noexcept;
        void*         _ptr        = nullptr;
        size_t        _size       = 0;
        VmaAllocator  _allocator  = nullptr;
        VmaAllocation _allocation = nullptr;
    };

    [[nodiscard]] auto Map(Allocator& allocator) noexcept -> std::expected<MappedRegion, ErrorCode>;
    [[nodiscard]] auto Handle() const noexcept -> VkBuffer {
        return _handle;
    }
    [[nodiscard]] auto Size() const noexcept -> size_t {
        return _requestedSize;
    }
    [[nodiscard]] auto Valid() const noexcept -> bool {
        return _handle != VK_NULL_HANDLE;
    }
    explicit operator bool() const noexcept {
        return Valid();
    }

    [[nodiscard]] auto Release() noexcept -> std::pair<VkBuffer, VmaAllocation>;

  private:
    VkBuffer      _handle        = VK_NULL_HANDLE;
    VmaAllocation _allocation    = nullptr;
    void*         _mappedData    = nullptr;
    VkDeviceSize  _requestedSize = 0;
};

inline BufferSlice::BufferSlice(const Buffer& b, VkDeviceAddress base) noexcept: BufferSlice(b.Handle(), base, 0, static_cast<VkDeviceSize>(b.Size())) {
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

template <typename T = uint32_t>
void FillBuffer(VkCommandBuffer cmd, const Buffer& buffer, VkDeviceSize offset = 0, T data = 0) {
    static_assert(sizeof(T) % 4 == 0, "Type must be 4-byte aligned for vkCmdFillBuffer");

    vkCmdFillBuffer(cmd, buffer.Handle(), offset, VK_WHOLE_SIZE, *reinterpret_cast<const uint32_t*>(&data));
}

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

inline void CopyBuffer(VkCommandBuffer cmd, const Buffer& src, const Buffer& dst, VkDeviceSize size, VkDeviceSize srcOffset = 0, VkDeviceSize dstOffset = 0) {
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

inline BufferBarrier::BufferBarrier(
    const Buffer&         buffer,
    VkPipelineStageFlags2 srcStage,
    VkAccessFlags2        srcAccess,
    VkPipelineStageFlags2 dstStage,
    VkAccessFlags2        dstAccess,
    VkDeviceSize          offset,
    VkDeviceSize          size,
    uint32_t              srcQueueFamily,
    uint32_t              dstQueueFamily
) noexcept:
    BufferBarrier(buffer.Handle(), srcStage, srcAccess, dstStage, dstAccess, offset, size, srcQueueFamily, dstQueueFamily) {
}

inline BufferBarrier::BufferBarrier(
    const Buffer& buffer,
    BarrierStage  srcStage,
    BarrierAccess srcAccess,
    BarrierStage  dstStage,
    BarrierAccess dstAccess,
    VkDeviceSize  offset,
    VkDeviceSize  size,
    uint32_t      srcQueueFamily,
    uint32_t      dstQueueFamily
) noexcept:
    BufferBarrier(buffer.Handle(), srcStage, srcAccess, dstStage, dstAccess, offset, size, srcQueueFamily, dstQueueFamily) {
}

inline auto BufferBarrier::TransferToCompute(const Buffer& buffer, VkDeviceSize offset, VkDeviceSize size) noexcept -> BufferBarrier {
    return TransferToCompute(buffer.Handle(), offset, size);
}

inline auto BufferBarrier::ComputeToTransfer(const Buffer& buffer, VkDeviceSize offset, VkDeviceSize size) noexcept -> BufferBarrier {
    return ComputeToTransfer(buffer.Handle(), offset, size);
}

inline auto BufferBarrier::IndirectToTransfer(const Buffer& buffer, VkDeviceSize offset, VkDeviceSize size) noexcept -> BufferBarrier {
    return IndirectToTransfer(buffer.Handle(), offset, size);
}

inline auto BufferBarrier::ComputeToIndirect(const Buffer& buffer, VkDeviceSize offset, VkDeviceSize size) noexcept -> BufferBarrier {
    return ComputeToIndirect(buffer.Handle(), offset, size);
}

inline auto BufferBarrier::ComputeWriteToRead(const Buffer& buffer, VkDeviceSize offset, VkDeviceSize size) noexcept -> BufferBarrier {
    return ComputeWriteToRead(buffer.Handle(), offset, size);
}

inline auto BufferBarrier::CopyWriteToWrite(const Buffer& buffer, VkDeviceSize offset, VkDeviceSize size) noexcept -> BufferBarrier {
    return CopyWriteToWrite(buffer.Handle(), offset, size);
}

inline auto Buffer::BarrierForComputeRead() const noexcept -> BufferBarrier {
    return BufferBarrier::ComputeWriteToRead(*this);
}

inline auto Buffer::BarrierForComputeReadWrite() const noexcept -> BufferBarrier {
    return BufferBarrier::TransferToCompute(*this);
}

inline auto Buffer::BarrierForIndirectRead() const noexcept -> BufferBarrier {
    return BufferBarrier::ComputeToIndirect(*this);
}

inline auto Buffer::BarrierComputeForTransferWrite() const noexcept -> BufferBarrier {
    return BufferBarrier::ComputeToTransfer(*this);
}

inline auto Buffer::BarrierIndirectForTransferWrite() const noexcept -> BufferBarrier {
    return BufferBarrier::IndirectToTransfer(*this);
}

inline auto Buffer::BarrierCopyWriteToWrite(VkDeviceSize offset, VkDeviceSize size) const noexcept -> BufferBarrier {
    return BufferBarrier::CopyWriteToWrite(*this, offset, size);
}

inline void Buffer::SyncForComputeRead(VkCommandBuffer cmd) const noexcept {
    BufferBarrier::ComputeWriteToRead(*this).Record(cmd);
}

inline void Buffer::SyncForComputeReadWrite(VkCommandBuffer cmd) const noexcept {
    BufferBarrier::TransferToCompute(*this).Record(cmd);
}

inline void Buffer::SyncForIndirectRead(VkCommandBuffer cmd) const noexcept {
    BufferBarrier::ComputeToIndirect(*this).Record(cmd);
}

inline void Buffer::SyncComputeForTransferWrite(VkCommandBuffer cmd) const noexcept {
    BufferBarrier::ComputeToTransfer(*this).Record(cmd);
}

inline void Buffer::SyncIndirectForTransferWrite(VkCommandBuffer cmd) const noexcept {
    BufferBarrier::IndirectToTransfer(*this).Record(cmd);
}

inline void Buffer::SyncCopyWriteToWrite(VkCommandBuffer cmd, VkDeviceSize offset, VkDeviceSize size) const noexcept {
    BufferBarrier::CopyWriteToWrite(*this, offset, size).Record(cmd);
}

inline auto BufferBarrier::TransferToIndirect(const Buffer& buffer, VkDeviceSize offset, VkDeviceSize size) noexcept -> BufferBarrier {
    return TransferToIndirect(buffer.Handle(), offset, size);
}

inline auto BufferBarrier::TransferToVertex(const Buffer& buffer, VkDeviceSize offset, VkDeviceSize size) noexcept -> BufferBarrier {
    return TransferToVertex(buffer.Handle(), offset, size);
}

inline auto BufferBarrier::QueueRelease(
    const Buffer&         buffer,
    VkPipelineStageFlags2 srcStage,
    VkAccessFlags2        srcAccess,
    uint32_t              srcQueueFamily,
    uint32_t              dstQueueFamily,
    VkDeviceSize          offset,
    VkDeviceSize          size
) noexcept -> BufferBarrier {
    return QueueRelease(buffer.Handle(), srcStage, srcAccess, srcQueueFamily, dstQueueFamily, offset, size);
}

inline auto BufferBarrier::QueueAcquire(
    const Buffer&         buffer,
    VkPipelineStageFlags2 dstStage,
    VkAccessFlags2        dstAccess,
    uint32_t              srcQueueFamily,
    uint32_t              dstQueueFamily,
    VkDeviceSize          offset,
    VkDeviceSize          size
) noexcept -> BufferBarrier {
    return QueueAcquire(buffer.Handle(), dstStage, dstAccess, srcQueueFamily, dstQueueFamily, offset, size);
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

    // QueueRef, not a template parameter: this one type backs both the graphics
    // and the transfer staging ring, and a tag here would ripple through every
    // uploader that holds it.
    [[nodiscard]] auto Init(Allocator& allocator, VkDevice device, QueueRef queue, VkDeviceSize capacity) noexcept
        -> std::expected<void, ErrorCode>;
    void Cleanup(bool drainDevice = true) noexcept;

    [[nodiscard]] auto Allocate(VkDeviceSize size, VkDeviceSize alignment = 4) noexcept -> Allocation;
    // The queue is the caller's, not the ring's: it is already tagged, and it is
    // the one the commands were recorded for. The ring's own QueueRef is kept only
    // so a mismatched pair is caught here instead of at a validation layer.
    template <SubmittableQueueTag Tag>
    [[nodiscard]] auto Submit(Queue<Tag> queue, ExecutableCommands<Tag> cmds) noexcept -> std::expected<uint64_t, ErrorCode> {
        if (queue.Family() != _queue.Family()) [[unlikely]] {
            // The ring hands its staging memory to whichever queue submits, so a
            // ring set up for the transfer family cannot be drained by the graphics
            // queue.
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

    Buffer               _stagingBuffer;
    Buffer::MappedRegion _mappedRegion;
    void*                _mappedPtr = nullptr;
    VkDeviceSize         _capacity  = 0;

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
