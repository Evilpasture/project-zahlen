// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Vulkan/Rendering.hpp"
#include "Vulkan/Execution/RenderQueue.hpp"
#include <Core/ErrorCode.hpp>
#include <cstring>
#include <format>
#include <sys/types.h>
#include <vector>
#include <vk_mem_alloc.h>

namespace ZHLN::Vk {

enum class BufferMapError : uint8_t {
    NotAllocated          ZHLN_ANNOTATION(ZHLN::Description<"Buffer owns no allocation to map"> {}) = 1,
    NotPersistentlyMapped ZHLN_ANNOTATION(ZHLN::Description<"Buffer was not created host-visible, so it has no persistent mapping"> {}),
    OutOfRange            ZHLN_ANNOTATION(ZHLN::Description<"Mapped range lies outside the buffer allocation"> {}),
};

enum class ImageCreationError : uint8_t {
    OutOfHostMemory        ZHLN_ANNOTATION(ZHLN::Description<"Out of host memory"> {}) = 1,
    OutOfDeviceMemory      ZHLN_ANNOTATION(ZHLN::Description<"Out of device memory"> {}),
    InvalidCaptureAddress  ZHLN_ANNOTATION(ZHLN::Description<"Invalid capture address"> {}),
    VulkanSubsystemFailure ZHLN_ANNOTATION(ZHLN::Description<"Vulkan subsystem failure"> {}),
    InvalidConfiguration   ZHLN_ANNOTATION(ZHLN::Description<"Invalid image configuration"> {}),
};

enum class AllocatorError : uint8_t {
    InitializationFailed ZHLN_ANNOTATION(ZHLN::Description<"Vulkan memory allocator initialization failed"> {}) = 1,
};

enum class StagingRingBufferError : uint8_t {
    StagingBufferCreationFailed ZHLN_ANNOTATION(ZHLN::Description<"Staging ring buffer allocation failed"> {}) = 1,
};

namespace {

void SetGeneratedBufferName(VmaAllocator allocator, GPUAddressTracker* tracker, VkBuffer buffer, BufferUsage usage, size_t size) noexcept {
    if (tracker == nullptr || !tracker->Enabled()) {
        return;
    }

    VmaAllocatorInfo allocatorInfo {};
    vmaGetAllocatorInfo(allocator, &allocatorInfo);
    const uint64_t    objectHandle = reinterpret_cast<uint64_t>(buffer);
    const std::string name         = std::format("Buffer[0x{:016X},usage=0x{:08X},size={}]", objectHandle, ToVk(usage), size);
    Debug::SetObjectName(*tracker, allocatorInfo.device, objectHandle, VK_OBJECT_TYPE_BUFFER, name);
}

void SetGeneratedImageName(VmaAllocator allocator, GPUAddressTracker* tracker, VkImage image, const VkImageCreateInfo& createInfo) noexcept {
    if (tracker == nullptr || !tracker->Enabled()) {
        return;
    }

    VmaAllocatorInfo allocatorInfo {};
    vmaGetAllocatorInfo(allocator, &allocatorInfo);
    const uint64_t    objectHandle = reinterpret_cast<uint64_t>(image);
    const std::string name         = std::format(
        "Image[0x{:016X},fmt={},{}x{}x{},mips={},layers={}]", objectHandle, static_cast<uint32_t>(createInfo.format), createInfo.extent.width,
        createInfo.extent.height, createInfo.extent.depth, createInfo.mipLevels, createInfo.arrayLayers
    );
    Debug::SetObjectName(*tracker, allocatorInfo.device, objectHandle, VK_OBJECT_TYPE_IMAGE, name);
}

[[nodiscard]] auto ToVmaUsage(MemoryUsage usage) noexcept -> VmaMemoryUsage {
    switch (usage) {
        case MemoryUsage::GPUOnly:
            return VMA_MEMORY_USAGE_GPU_ONLY;
        case MemoryUsage::CPUOnly:
            return VMA_MEMORY_USAGE_CPU_ONLY;
        case MemoryUsage::CPUToGPU:
            return VMA_MEMORY_USAGE_CPU_TO_GPU;
        case MemoryUsage::GPUToCPU:
            return VMA_MEMORY_USAGE_GPU_TO_CPU;
    }
    std::unreachable();
}
} // namespace

Allocator::~Allocator() noexcept {
    if (_handle != nullptr) {
        vmaDestroyAllocator(_handle);
    }
}

Allocator::Allocator(Allocator&& other) noexcept:
    _handle(std::exchange(other._handle, nullptr)), _addressTracker(std::exchange(other._addressTracker, nullptr)),
    _device(std::exchange(other._device, VK_NULL_HANDLE)), _sharingFamilies(other._sharingFamilies),
    _sharingFamilyCount(std::exchange(other._sharingFamilyCount, 0)) {
}

auto Allocator::operator=(Allocator&& other) noexcept -> Allocator& {
    if (this != &other) {
        if (_handle != nullptr) {
            vmaDestroyAllocator(_handle);
        }
        _handle             = std::exchange(other._handle, nullptr);
        _addressTracker     = std::exchange(other._addressTracker, nullptr);
        _device             = std::exchange(other._device, VK_NULL_HANDLE);
        _sharingFamilies    = other._sharingFamilies;
        _sharingFamilyCount = std::exchange(other._sharingFamilyCount, 0);
    }
    return *this;
}

std::expected<void, ErrorCode> Allocator::Init(VkInstance instance, VkPhysicalDevice physical, VkDevice device) noexcept {
    _device = device;
    const VmaVulkanFunctions vfuncs = {
        .vkGetInstanceProcAddr                   = vkGetInstanceProcAddr,
        .vkGetDeviceProcAddr                     = vkGetDeviceProcAddr,
        .vkGetPhysicalDeviceProperties           = vkGetPhysicalDeviceProperties,
        .vkGetPhysicalDeviceMemoryProperties     = vkGetPhysicalDeviceMemoryProperties,
        .vkAllocateMemory                        = vkAllocateMemory,
        .vkFreeMemory                            = vkFreeMemory,
        .vkMapMemory                             = vkMapMemory,
        .vkUnmapMemory                           = vkUnmapMemory,
        .vkFlushMappedMemoryRanges               = vkFlushMappedMemoryRanges,
        .vkInvalidateMappedMemoryRanges          = vkInvalidateMappedMemoryRanges,
        .vkBindBufferMemory                      = vkBindBufferMemory,
        .vkBindImageMemory                       = vkBindImageMemory,
        .vkGetBufferMemoryRequirements           = vkGetBufferMemoryRequirements,
        .vkGetImageMemoryRequirements            = vkGetImageMemoryRequirements,
        .vkCreateBuffer                          = vkCreateBuffer,
        .vkDestroyBuffer                         = vkDestroyBuffer,
        .vkCreateImage                           = vkCreateImage,
        .vkDestroyImage                          = vkDestroyImage,
        .vkCmdCopyBuffer                         = vkCmdCopyBuffer,
        .vkGetBufferMemoryRequirements2KHR       = vkGetBufferMemoryRequirements2,
        .vkGetImageMemoryRequirements2KHR        = vkGetImageMemoryRequirements2,
        .vkBindBufferMemory2KHR                  = vkBindBufferMemory2,
        .vkBindImageMemory2KHR                   = vkBindImageMemory2,
        .vkGetPhysicalDeviceMemoryProperties2KHR = vkGetPhysicalDeviceMemoryProperties2,
        .vkGetDeviceBufferMemoryRequirements     = vkGetDeviceBufferMemoryRequirements,
        .vkGetDeviceImageMemoryRequirements      = vkGetDeviceImageMemoryRequirements,
        .vkGetMemoryWin32HandleKHR               = nullptr,
#if VMA_GET_PHYSICAL_DEVICE_PROPERTIES2
        .vkGetPhysicalDeviceProperties2KHR = nullptr,
#endif
    };

    const VmaAllocatorCreateInfo info = {
        .flags                          = VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT,
        .physicalDevice                 = physical,
        .device                         = device,
        .preferredLargeHeapBlockSize    = 0,
        .pAllocationCallbacks           = nullptr,
        .pDeviceMemoryCallbacks         = nullptr,
        .pHeapSizeLimit                 = nullptr,
        .pVulkanFunctions               = &vfuncs,
        .instance                       = instance,
        .vulkanApiVersion               = VK_API_VERSION_1_3,
        .pTypeExternalMemoryHandleTypes = {},
    };

    VkResult res = vmaCreateAllocator(&info, &_handle);
    if (res != VK_SUCCESS) {
        return std::unexpected(AllocatorError::InitializationFailed);
    }
    return {};
}

std::expected<void, ErrorCode> Allocator::Init(const Context& ctx) noexcept {
    auto result = Init(ctx.Instance().Handle(), ctx.Physical(), ctx.Device());
    if (result) {
        _addressTracker = ctx.AddressTracker();

        // The families a concurrently shared buffer has to name, deduplicated once
        // here so Create() can offer QueueSharing::AnyQueue as a flag instead of a
        // family loop at every call site.
        const auto&      physical   = ctx.PhysicalInfo();
        const std::array candidates = {physical.graphicsFamily, physical.transferFamily, physical.computeFamily};
        _sharingFamilyCount         = 0;
        for (const uint32_t candidate: candidates) {
            bool seen = false;
            for (uint32_t i = 0; i < _sharingFamilyCount; ++i) {
                seen = seen || _sharingFamilies[i] == candidate;
            }
            if (!seen) {
                _sharingFamilies[_sharingFamilyCount++] = candidate;
            }
        }
    }
    return result;
}

void Allocator::DestroyImage(Image& image) const noexcept {
    DestroyImage(_handle, image);
}

void Allocator::DestroyReleased(VmaAllocator allocator, VkBuffer buffer, VmaAllocation allocation) noexcept {
    if (buffer != VK_NULL_HANDLE) {
        vmaDestroyBuffer(allocator, buffer, allocation);
    }
}

void Allocator::DestroyImage(VmaAllocator allocator, Image& image) noexcept {
    if (image.Valid()) {
        const auto [handle, allocation] = image.Release();
        vmaDestroyImage(allocator, handle, allocation);
    }
}

TypedBuffer<void>::TypedBuffer(TypedBuffer&& other) noexcept:
    _handle(std::exchange(other._handle, VK_NULL_HANDLE)), _allocation(std::exchange(other._allocation, nullptr)),
    _mappedData(std::exchange(other._mappedData, nullptr)), _requestedSize(std::exchange(other._requestedSize, 0)),
    _address(std::exchange(other._address, 0)) {
}

auto TypedBuffer<void>::operator=(TypedBuffer&& other) noexcept -> TypedBuffer& {
    if (this != &other) {
        ZHLN::Assert(!Valid(), "Buffer move assignment requires the previous allocation to be explicitly retired");
        _handle        = std::exchange(other._handle, VK_NULL_HANDLE);
        _allocation    = std::exchange(other._allocation, nullptr);
        _mappedData    = std::exchange(other._mappedData, nullptr);
        _requestedSize = std::exchange(other._requestedSize, 0);
        _address       = std::exchange(other._address, 0);
    }
    return *this;
}

auto TypedBuffer<void>::Release() noexcept -> std::pair<VkBuffer, VmaAllocation> {
    _mappedData    = nullptr;
    _requestedSize = 0;
    _address       = 0;
    return {std::exchange(_handle, VK_NULL_HANDLE), std::exchange(_allocation, nullptr)};
}

Image::Image(Image&& other) noexcept:
    _handle(std::exchange(other._handle, VK_NULL_HANDLE)), _allocation(std::exchange(other._allocation, nullptr)),
    _config(std::exchange(other._config, ImageConfig {})) {
}

auto Image::operator=(Image&& other) noexcept -> Image& {
    if (this != &other) {
        ZHLN::Assert(!Valid(), "Image move assignment requires the previous allocation to be explicitly retired");
        _handle     = std::exchange(other._handle, VK_NULL_HANDLE);
        _allocation = std::exchange(other._allocation, nullptr);
        _config     = std::exchange(other._config, ImageConfig {});
    }
    return *this;
}

auto Image::Release() noexcept -> std::pair<VkImage, VmaAllocation> {
    _config = {};
    return {std::exchange(_handle, VK_NULL_HANDLE), std::exchange(_allocation, nullptr)};
}

auto TypedBuffer<void>::Create(Allocator& allocator, size_t size, BufferUsage usage, MemoryUsage memUsage, QueueSharing sharing) noexcept
    -> std::expected<Buffer, ErrorCode> {
    return Create(allocator, size, usage, memUsage, 0, sharing);
}

auto TypedBuffer<void>::Create(
    Allocator& allocator, size_t size, BufferUsage usage, MemoryUsage memUsage, VkDeviceSize minAlignment, QueueSharing sharing
) noexcept -> std::expected<Buffer, ErrorCode> {
    if (sharing == QueueSharing::AnyQueue) {
        const auto families = allocator.SharingFamilies();
        if (families.size() > 1) {
            return Create(allocator, size, usage, memUsage, minAlignment, VK_SHARING_MODE_CONCURRENT, families);
        }
    }
    return Create(allocator, size, usage, memUsage, minAlignment, VK_SHARING_MODE_EXCLUSIVE, {});
}

auto TypedBuffer<void>::Create(
    Allocator&                allocatorRef,
    size_t                    size,
    BufferUsage               usage,
    MemoryUsage               memUsage,
    VkDeviceSize              minAlignment,
    VkSharingMode             sharingMode,
    std::span<const uint32_t> queueFamilyIndices
) noexcept -> std::expected<Buffer, ErrorCode> {
    VmaAllocator      allocator = allocatorRef.Handle();
    VkBuffer          buffer    = VK_NULL_HANDLE;
    VmaAllocation     alloc     = nullptr;
    VmaAllocationInfo info      = {};

    VkDeviceSize effectiveAlignment = minAlignment;
    if (HasAnyFlags(usage, BufferUsage::AccelerationStructureStorage | BufferUsage::AccelerationStructureBuildInput)) {
        effectiveAlignment = std::max(effectiveAlignment, static_cast<VkDeviceSize>(256));
    }

    const VkBufferCreateInfo buffer_info = {
        .sType                 = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .pNext                 = nullptr,
        .flags                 = 0,
        .size                  = size,
        .usage                 = ToVk(usage),
        .sharingMode           = sharingMode,
        .queueFamilyIndexCount = static_cast<uint32_t>(queueFamilyIndices.size()),
        .pQueueFamilyIndices   = queueFamilyIndices.empty() ? nullptr : queueFamilyIndices.data()
    };

    VmaAllocationCreateInfo alloc_info = {
        .flags          = 0,
        .usage          = ToVmaUsage(memUsage),
        .requiredFlags  = 0,
        .preferredFlags = 0,
        .memoryTypeBits = 0,
        .pool           = nullptr,
        .pUserData      = nullptr,
        .priority       = 0.0F,
        .minAlignment   = effectiveAlignment
    };

    if (memUsage == MemoryUsage::CPUOnly || memUsage == MemoryUsage::CPUToGPU || memUsage == MemoryUsage::GPUToCPU) {
        alloc_info.flags |= VMA_ALLOCATION_CREATE_MAPPED_BIT;
    }

#if defined(VMA_VERSION_MAJOR) && defined(VMA_VERSION_MINOR) && (VMA_VERSION_MAJOR > 3 || (VMA_VERSION_MAJOR == 3 && VMA_VERSION_MINOR >= 1))
    alloc_info.minAlignment = effectiveAlignment;
#endif

    VkResult res = vmaCreateBuffer(allocator, &buffer_info, &alloc_info, &buffer, &alloc, &info);
    if (res != VK_SUCCESS) [[unlikely]] {
        switch (res) {
            case VK_ERROR_OUT_OF_HOST_MEMORY:
                return std::unexpected(BufferCreationError::OutOfHostMemory);

            case VK_ERROR_OUT_OF_DEVICE_MEMORY:
                return std::unexpected(BufferCreationError::OutOfDeviceMemory);

            case VK_ERROR_INVALID_OPAQUE_CAPTURE_ADDRESS:
                return std::unexpected(BufferCreationError::InvalidCaptureAddress);

            default:
                return std::unexpected(BufferCreationError::VulkanSubsystemFailure);
        }
    }

    SetGeneratedBufferName(allocator, allocatorRef._addressTracker, buffer, usage, size);

    Buffer b;
    b._handle        = buffer;
    b._allocation    = alloc;
    b._mappedData    = info.pMappedData;
    b._requestedSize = size;

    // Where the device sees it, asked here and only here: the one moment the handle
    // is known to be alive. A buffer that never asked to be addressable reports
    // zero, which is what "no address" has always meant in this codebase.
    if (HasFlag(usage, BufferUsage::ShaderDeviceAddress) && allocatorRef._device != VK_NULL_HANDLE) {
        const VkBufferDeviceAddressInfo addressInfo {
            .sType  = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO,
            .pNext  = nullptr,
            .buffer = buffer,
        };
        b._address = vkGetBufferDeviceAddress(allocatorRef._device, &addressInfo);
    }
    return b;
}

void TypedBuffer<void>::Flush(Allocator& allocatorRef, VkDeviceSize offset, VkDeviceSize size) noexcept {
    VmaAllocator allocator = allocatorRef.Handle();
    if (Valid()) {
        vmaFlushAllocation(allocator, _allocation, offset, size);
    }
}

TypedBuffer<void>::MappedRegion::MappedRegion(Allocator& alloc, VmaAllocation allocation, void* ptr, size_t size) noexcept:
    _ptr(ptr), _size(size), _allocator(alloc.Handle()), _allocation(allocation) {
}

TypedBuffer<void>::MappedRegion::~MappedRegion() noexcept {
    Cleanup();
}

void TypedBuffer<void>::MappedRegion::Cleanup() noexcept {
    if (_allocator != nullptr && _allocation != nullptr) {
        vmaFlushAllocation(_allocator, _allocation, 0, VK_WHOLE_SIZE);
    }
    _allocator  = nullptr;
    _allocation = nullptr;
    _ptr        = nullptr;
    _size       = 0;
}

TypedBuffer<void>::MappedRegion::MappedRegion(MappedRegion&& other) noexcept:
    _ptr(std::exchange(other._ptr, nullptr)), _size(std::exchange(other._size, 0)), _allocator(std::exchange(other._allocator, nullptr)),
    _allocation(std::exchange(other._allocation, nullptr)) {
}

auto TypedBuffer<void>::MappedRegion::operator=(MappedRegion&& other) noexcept -> MappedRegion& {
    if (this != &other) {
        Cleanup();
        _ptr        = std::exchange(other._ptr, nullptr);
        _size       = std::exchange(other._size, 0);
        _allocator  = std::exchange(other._allocator, nullptr);
        _allocation = std::exchange(other._allocation, nullptr);
    }
    return *this;
}

auto TypedBuffer<void>::Map(Allocator& allocatorRef) noexcept -> std::expected<MappedRegion, ErrorCode> {
    if (!Valid()) {
        return std::unexpected(BufferMapError::NotAllocated);
    }
    if (_mappedData == nullptr) {
        return std::unexpected(BufferMapError::NotPersistentlyMapped);
    }
    return MappedRegion {allocatorRef, _allocation, _mappedData, _requestedSize};
}

auto TypedBuffer<void>::MapRange(Allocator& allocatorRef, VkDeviceSize offset, VkDeviceSize size) noexcept
    -> std::expected<MappedRegion, ErrorCode> {
    if (!Valid()) {
        return std::unexpected(BufferMapError::NotAllocated);
    }
    if (_mappedData == nullptr) {
        return std::unexpected(BufferMapError::NotPersistentlyMapped);
    }
    if (offset > _requestedSize || size > _requestedSize - offset) {
        return std::unexpected(BufferMapError::OutOfRange);
    }
    return MappedRegion {
        allocatorRef, _allocation, static_cast<std::byte*>(_mappedData) + offset, static_cast<size_t>(size)
    };
}

auto UploadToBuffer(Allocator& allocatorRef, VkCommandBuffer cmd, Buffer& dst, const void* data, size_t size) noexcept -> Buffer {
    if (data == nullptr || size == 0 || !dst.Valid() || cmd == VK_NULL_HANDLE) {
        return {};
    }

    auto staging_res = Buffer::Create(allocatorRef, size, BufferUsage::TransferSrc, MemoryUsage::CPUOnly);
    if (!staging_res) {
        return {};
    }

    Buffer staging = std::move(*staging_res);

    {
        auto mapped = staging.Map(allocatorRef);
        if (!mapped) {
            allocatorRef.DestroyBuffer(staging);
            return {};
        }
        std::memcpy(mapped->Data(), data, size);
    }

    CopyBuffer(cmd, staging, dst, static_cast<VkDeviceSize>(size));
    return staging;
}

auto Image::Create(Allocator& allocatorRef, ImageConfig config) noexcept -> std::expected<Image, ErrorCode> {
    using enum ImageCreationError;
    if (!allocatorRef.Valid() || config.format == VK_FORMAT_UNDEFINED || config.extent.width == 0 || config.extent.height == 0 || config.extent.depth == 0 ||
        config.mipLevels == 0 || config.arrayLayers == 0 || config.usage == ImageUsage::None) {
        return std::unexpected(InvalidConfiguration);
    }

    VkImageType imageType = VK_IMAGE_TYPE_2D;
    switch (config.dimension) {
        case ImageDimension::Texture2D:
            if (config.extent.depth != 1) {
                return std::unexpected(InvalidConfiguration);
            }
            imageType = VK_IMAGE_TYPE_2D;
            break;
        case ImageDimension::Texture3D:
            if (config.arrayLayers != 1 || config.cubeCompatible || config.samples != VK_SAMPLE_COUNT_1_BIT) {
                return std::unexpected(InvalidConfiguration);
            }
            imageType = VK_IMAGE_TYPE_3D;
            break;
        default:
            return std::unexpected(InvalidConfiguration);
    }

    if (config.cubeCompatible && (config.dimension != ImageDimension::Texture2D || config.extent.width != config.extent.height || config.arrayLayers < 6 ||
                                  config.arrayLayers % 6 != 0)) {
        return std::unexpected(InvalidConfiguration);
    }
    if (config.samples != VK_SAMPLE_COUNT_1_BIT && config.mipLevels != 1) {
        return std::unexpected(InvalidConfiguration);
    }

    const VkImageCreateInfo info {
        .sType                 = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .pNext                 = nullptr,
        .flags                 = config.cubeCompatible ? static_cast<VkImageCreateFlags>(VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT) : VkImageCreateFlags {},
        .imageType             = imageType,
        .format                = config.format,
        .extent                = config.extent,
        .mipLevels             = config.mipLevels,
        .arrayLayers           = config.arrayLayers,
        .samples               = config.samples,
        .tiling                = config.tiling,
        .usage                 = ToVk(config.usage),
        .sharingMode           = VK_SHARING_MODE_EXCLUSIVE,
        .queueFamilyIndexCount = 0,
        .pQueueFamilyIndices   = nullptr,
        .initialLayout         = VK_IMAGE_LAYOUT_UNDEFINED,
    };

    VmaAllocator                  allocator  = allocatorRef.Handle();
    VkImage                       img        = VK_NULL_HANDLE;
    VmaAllocation                 alloc      = nullptr;
    const VmaAllocationCreateInfo alloc_info = {
        .flags          = {},
        .usage          = ToVmaUsage(config.memory),
        .requiredFlags  = {},
        .preferredFlags = {},
        .memoryTypeBits = {},
        .pool           = {},
        .pUserData      = {},
        .priority       = {},
        .minAlignment   = {},
    };

    const VkResult res = vmaCreateImage(allocator, &info, &alloc_info, &img, &alloc, nullptr);
    if (res != VK_SUCCESS) [[unlikely]] {
        switch (res) {
            case VK_ERROR_OUT_OF_HOST_MEMORY:
                return std::unexpected(OutOfHostMemory);
            case VK_ERROR_OUT_OF_DEVICE_MEMORY:
                return std::unexpected(OutOfDeviceMemory);
            case VK_ERROR_INVALID_OPAQUE_CAPTURE_ADDRESS:
                return std::unexpected(InvalidCaptureAddress);
            default:
                return std::unexpected(VulkanSubsystemFailure);
        }
    }

    SetGeneratedImageName(allocator, allocatorRef._addressTracker, img, info);
    Image result;
    result._handle     = img;
    result._allocation = alloc;
    result._config     = config;
    return result;
}

auto AttachmentView::Create(VkDevice device, ImageView view) -> std::expected<AttachmentView, ErrorCode> {
    using enum AttachmentViewCreationError;
    if (device == VK_NULL_HANDLE || !view.Valid() || view.Aspect() == VK_IMAGE_ASPECT_NONE) {
        return std::unexpected(InvalidConfiguration);
    }

    // The one place an attachment view needs the raw struct: vkCreateImageView.
    VkImageViewCreateInfo info = view.AsCreateInfo();
    // AsCreateInfo() narrows combined depth/stencil to DEPTH for descriptors; an attachment
    // view keeps the exact aspect it was asked for (the Image::CreateAttachmentView contract).
    info.subresourceRange.aspectMask = view.Aspect();
    if (info.subresourceRange.levelCount == 0 || info.subresourceRange.layerCount == 0) {
        return std::unexpected(InvalidConfiguration);
    }

    VkImageView    handle = VK_NULL_HANDLE;
    const VkResult result = vkCreateImageView(device, &info, nullptr, &handle);
    if (result != VK_SUCCESS) {
        switch (result) {
            case VK_ERROR_OUT_OF_HOST_MEMORY:
                return std::unexpected(OutOfHostMemory);
            case VK_ERROR_OUT_OF_DEVICE_MEMORY:
                return std::unexpected(OutOfDeviceMemory);
            default:
                return std::unexpected(CreationFailed);
        }
    }
    return AttachmentView {device, handle, view};
}

auto Image::CreateAttachmentView(
    VkDevice           device,
    VkImageAspectFlags aspect,
    uint32_t           baseMip,
    uint32_t           mipCount,
    uint32_t           baseLayer,
    uint32_t           layerCount,
    VkImageViewType    viewType
) const -> std::expected<AttachmentView, ErrorCode> {
    using enum AttachmentViewCreationError;
    if (!Valid() || device == VK_NULL_HANDLE) {
        return std::unexpected(InvalidConfiguration);
    }
    if (baseMip >= _config.mipLevels || baseLayer >= _config.arrayLayers ||
        (mipCount != VK_REMAINING_MIP_LEVELS && (mipCount == 0 || mipCount > _config.mipLevels - baseMip)) ||
        (layerCount != VK_REMAINING_ARRAY_LAYERS && (layerCount == 0 || layerCount > _config.arrayLayers - baseLayer))) {
        return std::unexpected(InvalidConfiguration);
    }
    const VkImageAspectFlags effectiveAspect = aspect != VK_IMAGE_ASPECT_NONE ? aspect : GetFormatAspect(_config.format);
    const VkImageAspectFlags formatAspect    = GetFormatAspect(_config.format);
    if (effectiveAspect == VK_IMAGE_ASPECT_NONE || (effectiveAspect & formatAspect) != effectiveAspect) {
        return std::unexpected(InvalidConfiguration);
    }
    if (viewType == VK_IMAGE_VIEW_TYPE_3D && (_config.dimension != ImageDimension::Texture3D || baseLayer != 0)) {
        return std::unexpected(InvalidConfiguration);
    }
    if ((viewType == VK_IMAGE_VIEW_TYPE_CUBE || viewType == VK_IMAGE_VIEW_TYPE_CUBE_ARRAY) && !_config.cubeCompatible) {
        return std::unexpected(InvalidConfiguration);
    }

    return AttachmentView::Create(device, View(effectiveAspect, baseMip, mipCount, baseLayer, layerCount, viewType));
}

StagingRingBuffer::StagingRingBuffer(StagingRingBuffer&& other) noexcept:
    _allocator(std::exchange(other._allocator, nullptr)), _device(std::exchange(other._device, VK_NULL_HANDLE)),
    _queue(std::exchange(other._queue, QueueRef {})),
    _stagingBuffer(std::move(other._stagingBuffer)), _mappedRegion(std::move(other._mappedRegion)), _mappedPtr(std::exchange(other._mappedPtr, nullptr)),
    _capacity(std::exchange(other._capacity, 0)), _head(std::exchange(other._head, 0)), _tail(std::exchange(other._tail, 0)),
    _timelineSemaphore(std::move(other._timelineSemaphore)), _timelineValue(std::exchange(other._timelineValue, 0)),
    _activeAllocations(std::move(other._activeAllocations)), _retiredPools(std::move(other._retiredPools)) {
}

auto StagingRingBuffer::operator=(StagingRingBuffer&& other) noexcept -> StagingRingBuffer& {
    if (this != &other) {
        Cleanup();
        _allocator         = std::exchange(other._allocator, nullptr);
        _device            = std::exchange(other._device, VK_NULL_HANDLE);
        _queue             = std::exchange(other._queue, QueueRef {});
        _stagingBuffer     = std::move(other._stagingBuffer);
        _mappedRegion      = std::move(other._mappedRegion);
        _mappedPtr         = std::exchange(other._mappedPtr, nullptr);
        _capacity          = std::exchange(other._capacity, 0);
        _head              = std::exchange(other._head, 0);
        _tail              = std::exchange(other._tail, 0);
        _timelineSemaphore = std::move(other._timelineSemaphore);
        _timelineValue     = std::exchange(other._timelineValue, 0);
        _activeAllocations = std::move(other._activeAllocations);
        _retiredPools      = std::move(other._retiredPools);
    }
    return *this;
}

auto StagingRingBuffer::Init(Allocator& allocator, VkDevice device, QueueRef queue, VkDeviceSize capacity) noexcept
    -> std::expected<void, ErrorCode> {
    Cleanup();
    _allocator = &allocator;
    _device    = device;
    _queue     = queue;
    _capacity  = capacity;

    auto timeline = Semaphore::CreateTimeline(_device);
    if (!timeline) [[unlikely]] {
        return std::unexpected(timeline.error());
    }
    _timelineSemaphore = std::move(*timeline);

    auto staging_res = Buffer::Create(*_allocator, _capacity, BufferUsage::TransferSrc, MemoryUsage::CPUOnly);
    if (!staging_res.has_value()) {
        _timelineSemaphore = {};
        return std::unexpected(StagingRingBufferError::StagingBufferCreationFailed);
    }
    _stagingBuffer = std::move(*staging_res);

    auto mapped = _stagingBuffer.Map(*_allocator);
    if (!mapped) {
        Cleanup();
        return std::unexpected(mapped.error());
    }
    _mappedRegion = std::move(*mapped);
    _mappedPtr    = _mappedRegion.Data();
    return {};
}

void StagingRingBuffer::Cleanup(const bool drainDevice) noexcept {
    if (_device != VK_NULL_HANDLE) {
        if (drainDevice && _stagingBuffer.Valid()) {
            vkDeviceWaitIdle(_device);
        }
        _mappedRegion = {};
        if (_allocator != nullptr) {
            Allocator::DestroyBuffer(_allocator->Handle(), _stagingBuffer);
        }
        for (auto& rp: _retiredPools) {
            vkDestroyCommandPool(_device, rp.pool, nullptr);
        }
        _retiredPools.clear();
        _timelineSemaphore = {};
        _activeAllocations.clear();
        _mappedPtr = nullptr;
        _device    = VK_NULL_HANDLE;
        _allocator = nullptr;
        _queue     = {};
        _capacity  = 0;
        _head = _tail  = 0;
        _timelineValue = 0;
    }
}

void StagingRingBuffer::Recycle() noexcept {
    if (!_timelineSemaphore.Valid()) {
        return;
    }

    uint64_t completed_value = 0;
    vkGetSemaphoreCounterValue(_device, _timelineSemaphore.Get(), &completed_value);

    while (!_activeAllocations.empty() && _activeAllocations.front().timelineValue > 0 && _activeAllocations.front().timelineValue <= completed_value) {
        _tail = (_activeAllocations.front().offset + _activeAllocations.front().size) % _capacity;
        _activeAllocations.erase(_activeAllocations.begin());
    }

    for (auto it = _retiredPools.begin(); it != _retiredPools.end();) {
        if (it->timelineValue <= completed_value) {
            vkDestroyCommandPool(_device, it->pool, nullptr);
            it = _retiredPools.erase(it);
        } else {
            ++it;
        }
    }
}

void StagingRingBuffer::RetirePool(VkCommandPool pool, uint64_t timelineValue) noexcept {
    _retiredPools.push_back({.pool = pool, .timelineValue = timelineValue});
}

auto StagingRingBuffer::Allocate(VkDeviceSize size, VkDeviceSize alignment) noexcept -> std::expected<Allocation, ErrorCode> {
    // Ring alignment is a bit-mask round-up, so require a non-zero power of
    // two. Its default 4-byte allocation alignment was enough for RGBA8 but
    // not an RGBA16F VkBufferImageCopy: Vulkan requires bufferOffset to align
    // to its 8-byte texel block. Establish 8 bytes centrally so every default
    // ring slice is valid for every currently supported texture upload, without
    // making the broadly included TextureUploader header a rebuild trigger.
    if (_mappedPtr == nullptr) {
        return std::unexpected(StagingError::MemoryMappingFailed);
    }
    if (size == 0 || alignment == 0 || (alignment & (alignment - 1u)) != 0u) {
        return std::unexpected(StagingError::InvalidBufferDimensions);
    }
    if (size > _capacity) {
        return std::unexpected(StagingError::StagingSpaceExhausted);
    }
    alignment = std::max<VkDeviceSize>(alignment, 8u);
    Recycle();

    VkDeviceSize aligned_head = (_head + alignment - 1) & ~(alignment - 1);
    bool         wrap         = false;

    if (aligned_head + size > _capacity) {
        aligned_head = 0;
        wrap         = true;
    }

    while (true) {
        bool has_space = false;

        if (_activeAllocations.empty()) {
            has_space = true;
        } else if (_tail <= _head) {
            if (wrap) {
                has_space = (size < _tail);
            } else {
                has_space = true;
            }
        } else {
            if (wrap) {
                has_space = false;
            } else {
                has_space = (aligned_head + size < _tail);
            }
        }

        if (has_space) {
            break;
        }

        if (_activeAllocations.empty()) {
            return std::unexpected(StagingError::StagingSpaceExhausted);
        }

        uint64_t wait_val = _activeAllocations.front().timelineValue;
        if (wait_val == 0) {
            return std::unexpected(StagingError::StagingSpaceExhausted);
        }

        VkSemaphore         sem_handle = _timelineSemaphore.Get();
        VkSemaphoreWaitInfo wait_info  = {
            .sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO, .pNext = nullptr, .flags = 0, .semaphoreCount = 1, .pSemaphores = &sem_handle, .pValues = &wait_val
        };
        if (const VkResult res = vkWaitSemaphores(_device, &wait_info, UINT64_MAX); res != VK_SUCCESS) {
            return std::unexpected(res == VK_ERROR_DEVICE_LOST ? ErrorCode(CommandRingError::DeviceLost) : ErrorCode(CommandRingError::WaitFailed));
        }
        Recycle();
    }

    _head = aligned_head + size;
    _activeAllocations.push_back({.offset = aligned_head, .size = size, .timelineValue = 0});

    return Allocation {
        .slice = BufferSlice {_stagingBuffer.Handle(), 0, aligned_head, size}, .mappedData = static_cast<char*>(_mappedPtr) + aligned_head, .timelineValue = 0
    };
}

DeletionQueue::~DeletionQueue() {
    Drain();
}

void DeletionQueue::Drain() noexcept {
    Lock(_mutex, [&] {
        for (auto& queue: _queues) {
            CleanupQueue(queue);
            queue.clear();
        }
    });
}

void DeletionQueue::Enqueue(Image&& image) noexcept {
    if (!image.Valid())
        return;
    Lock(_mutex, [&] {
        const auto [handle, allocation] = image.Release();
        _queues[_currentFrameIndex].push_back({.type = DeferredDeletionEntry::Type::Image, .allocation = allocation, .image = handle});
    });
}

void DeletionQueue::EnqueueAttachmentView(VkDevice device, AttachmentView&& view) noexcept {
    if (!view.Valid())
        return;
    Lock(_mutex, [&] {
        _queues[_currentFrameIndex].push_back({.type = DeferredDeletionEntry::Type::AttachmentView, .device = device, .imageView = view.Release()});
    });
}

void DeletionQueue::EnqueueAccelerationStructure(VkDevice device, AccelerationStructure&& handle) noexcept {
    if (!handle.Valid())
        return;
    Lock(_mutex, [&] {
        _queues[_currentFrameIndex].push_back(
            {.type = DeferredDeletionEntry::Type::AccelerationStructure, .device = device, .accelerationStructure = handle.Release()}
        );
    });
}

void DeletionQueue::EnqueuePipeline(VkDevice device, VkPipeline pipeline) noexcept {
    if (pipeline == VK_NULL_HANDLE)
        return;
    Lock(_mutex, [&] { _queues[_currentFrameIndex].push_back({.type = DeferredDeletionEntry::Type::Pipeline, .device = device, .pipeline = pipeline}); });
}

void DeletionQueue::BeginFrame(uint32_t frameIndex) noexcept {
    Lock(_mutex, [&] {
        _currentFrameIndex = FrameSlot(frameIndex);
        auto& queue        = _queues[_currentFrameIndex];
        CleanupQueue(queue);
        queue.clear();
    });
}

void DeletionQueue::CleanupQueue(std::span<const DeferredDeletionEntry> queue) noexcept {
    for (const auto& entry: queue) {
        switch (entry.type) {
            case DeferredDeletionEntry::Type::Buffer:
                vmaDestroyBuffer(_allocator != nullptr ? _allocator->Handle() : nullptr, entry.buffer, entry.allocation);
                break;
            case DeferredDeletionEntry::Type::Image:
                vmaDestroyImage(_allocator != nullptr ? _allocator->Handle() : nullptr, entry.image, entry.allocation);
                break;
            case DeferredDeletionEntry::Type::AttachmentView:
                if (entry.device != VK_NULL_HANDLE && entry.imageView != VK_NULL_HANDLE) {
                    vkDestroyImageView(entry.device, entry.imageView, nullptr);
                }
                break;
            case DeferredDeletionEntry::Type::AccelerationStructure:
                vkDestroyAccelerationStructureKHR(entry.device, entry.accelerationStructure, nullptr);
                break;
            case DeferredDeletionEntry::Type::Pipeline:
                vkDestroyPipeline(entry.device, entry.pipeline, nullptr);
                break;
        }
    }
}

} // namespace ZHLN::Vk
