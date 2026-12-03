// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "vulkan/VulkanHeader.hpp"

#include "vulkan/pipeline/DescriptorMapping.hpp"
#include "vulkan/pipeline/ShaderProgram.hpp"

#include <Zahlen/Log.hpp>

#include <core/ErrorCode.hpp>
#include <optional>
#include <string>
#include "vulkan/pipeline/DescriptorHeap.hpp"
#include "vulkan/pipeline/DescriptorWrites.hpp"
#include "vulkan/pipeline/PushDataLayout.hpp"
#include "vulkan/memory/BufferSlice.hpp"
#include "vulkan/memory/DeviceAddress.hpp"
#include "vulkan/memory/ImageSlice.hpp"
#include "vulkan/memory/ImageView.hpp"
#include "vulkan/pipeline/ReflectedLayout.hpp"

namespace ZHLN::Vk {

[[nodiscard]] constexpr auto NameHash(std::string_view name) noexcept -> uint32_t {
    uint32_t hash = 2166136261u;
    for (const char c: name) {
        hash = (hash ^ static_cast<uint8_t>(c)) * 16777619u;
    }
    return hash;
}

struct HeapPassBindings {
    // The mappings this set declares: semantic rows, 32 bytes each, owned here.
    // Nothing in this header materializes them; a build site asks a
    // HeapMappingArena for the driver struct when it creates a pipeline.
    HeapMappingTable mappings;

    std::vector<uint32_t>    samplerSlots;
    std::vector<std::string> samplerNames;

    [[nodiscard]] auto FindSamplerPosition(std::string_view name) const noexcept -> std::optional<uint32_t> {
        const uint32_t hash  = NameHash(name);
        const auto     count = static_cast<uint32_t>(samplerNames.size());
        for (uint32_t i = 0; i < count; ++i) {
            if (NameHash(samplerNames[i]) == hash && samplerNames[i] == name) {
                return i;
            }
        }
        return std::nullopt;
    }

    struct ResourceBinding {
        std::string      name;
        uint32_t         nameHash       = 0;
        VkDescriptorType descriptorType = VK_DESCRIPTOR_TYPE_MAX_ENUM;
    };
    std::vector<ResourceBinding> resources;

    [[nodiscard]] auto FindResourceOrdinal(std::string_view name) const noexcept -> std::optional<uint32_t> {
        const uint32_t hash  = NameHash(name);
        const auto     count = static_cast<uint32_t>(resources.size());
        for (uint32_t ordinal = 0; ordinal < count; ++ordinal) {
            if (resources[ordinal].nameHash == hash && resources[ordinal].name == name) {
                return ordinal;
            }
        }
        return std::nullopt;
    }

    uint32_t setIndex        = 0;
    uint32_t indexPushOffset = 0;

    HeapLifecycle lifecycle = HeapLifecycle::Frame;

    uint32_t resourceBindingCount = 0;
};

inline constexpr auto IsHeapSamplerType(VkDescriptorType t) noexcept -> bool {
    return t == VK_DESCRIPTOR_TYPE_SAMPLER;
}

[[nodiscard]] inline auto BuildHeapPassBindings(
    HeapManager&        heap,
    const ReflectedSet& set,
    uint32_t            setIndex,
    uint32_t            indexPushOffset,
    HeapLifecycle       lifecycle,
    HeapPassBindings&   out
) noexcept -> std::expected<void, ErrorCode> {
    out.mappings.clear();
    out.samplerSlots.clear();
    out.samplerNames.clear();
    out.resources.clear();
    out.setIndex             = setIndex;
    out.indexPushOffset      = indexPushOffset;
    out.lifecycle            = lifecycle;
    out.resourceBindingCount = 0;

    if (indexPushOffset == 0) [[unlikely]] {
        return std::unexpected(DescriptorHeapError::MappingFailed);
    }

    uint32_t resourceCount = 0;
    for (const auto& b: set.bindings) {
        if (!IsHeapSamplerType(b.descriptorType)) {
            ++resourceCount;
        }
    }

    out.resourceBindingCount = resourceCount;

    uint32_t ordinal = 0;

    for (const auto& b: set.bindings) {
        // A sampler binding is registered by the heap itself: slot allocation and
        // the mapping that addresses it happen in one call.
        if (IsHeapSamplerType(b.descriptorType)) {
            auto slot = heap.ApplyNewSamplerMapping(out.mappings, setIndex, b.binding, VK_SPIRV_RESOURCE_TYPE_SAMPLER_BIT_EXT);
            if (!slot) [[unlikely]] {
                return std::unexpected(slot.error());
            }
            out.samplerSlots.push_back(slot->index);
            out.samplerNames.push_back(b.name);
            continue;
        }

        VkSpirvResourceTypeFlagsEXT mask = VK_SPIRV_RESOURCE_TYPE_ALL_EXT;
        switch (b.descriptorType) {
            case VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE:
            case VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER:
                mask = (b.descriptorType == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER) ? VK_SPIRV_RESOURCE_TYPE_COMBINED_SAMPLED_IMAGE_BIT_EXT :
                                                                                          VK_SPIRV_RESOURCE_TYPE_SAMPLED_IMAGE_BIT_EXT;
                break;
            case VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:
                mask = VK_SPIRV_RESOURCE_TYPE_READ_WRITE_IMAGE_BIT_EXT;
                break;
            case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER:
                mask = VK_SPIRV_RESOURCE_TYPE_UNIFORM_BUFFER_BIT_EXT;
                break;
            case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER:
                mask = VK_SPIRV_RESOURCE_TYPE_ALL_EXT;
                break;
            case VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR:
                mask = VK_SPIRV_RESOURCE_TYPE_ACCELERATION_STRUCTURE_BIT_EXT;
                break;
            default:
                mask = VK_SPIRV_RESOURCE_TYPE_ALL_EXT;
                break;
        }

        // The heap expands this into a push-index mapping; the byte offset the
        // ordinal implies is computed at materialization, never here.
        heap.ApplyPushIndexMapping(out.mappings, setIndex, b.binding, mask, ordinal, indexPushOffset);

        if (b.descriptorType == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER) {
            auto smp = heap.ApplyPairedSamplerMapping(out.mappings.back());
            if (!smp) [[unlikely]] {
                return std::unexpected(smp.error());
            }
        }
        out.resources.push_back(
            {.name = b.name, .nameHash = NameHash(b.name), .descriptorType = b.descriptorType}
        );
        ++ordinal;
    }
    return {};
}

template <typename Declared, typename... Samplers>
inline void InitHeapPassSamplers(HeapManager& heap, const HeapPassBindings& b, const Samplers&... samplers) noexcept {
    static_assert(
        NamesCoverDeclarations<Declared, SamplerBindings, Samplers...>(),
        "a descriptor-heap sampler init does not name every sampler its block declares (<ShaderBindings.hpp>)"
    );
    static_assert(
        NamesAreDeclared<Declared, SamplerBindings, Samplers...>(),
        "a descriptor-heap sampler init names a sampler its block does not declare (<ShaderBindings.hpp>): a typo, or a name written through Vk::UnreadSampler"
    );
    static_assert(NamesAreDistinct<Samplers...>(), "a descriptor-heap sampler init names one sampler twice");

    constexpr uint32_t kMaxTrackedSamplers = 32;
    ZHLN::Assert(b.samplerSlots.size() <= kMaxTrackedSamplers);
    std::array<bool, kMaxTrackedSamplers> initialized {};

    uint32_t          written = 0;
    SamplerWriteBatch batch;
    const auto        init = [&](const auto& sampler) {
        using SamplerT      = std::remove_cvref_t<decltype(sampler)>;
        const auto position = b.FindSamplerPosition(SamplerT::name);
        if (!position) {
            return;
        }
        ZHLN::Assert(
            !initialized[*position], "descriptor-heap sampler init: sampler '{}' of set {} is initialized twice", SamplerT::name, b.setIndex
        );
        initialized[*position] = true;
        batch.AddSampler(SamplerSlotID {b.samplerSlots[*position]}, sampler.value);
        ++written;
    };
    (init(samplers), ...);
    heap.WriteSamplers(batch);

    ZHLN::Assert(
        written == b.samplerSlots.size(), "descriptor-heap sampler init: {} of {} samplers of set {} were initialized; the rest sample an unwritten slot",
        written, b.samplerSlots.size(), b.setIndex
    );
}

inline void PushHeapFrameAddresses(
    VkCommandBuffer cmd, std::span<const uint32_t> offsets, std::span<const VkDeviceAddress> addresses
) noexcept {
    const size_t count = std::min(addresses.size(), offsets.size());
    for (size_t i = 0; i < count; ++i) {
        PushData(cmd, offsets[i], addresses[i]);
    }
}

inline void PushHeapFrameAddresses(
    VkCommandBuffer cmd, const HeapPushDataLayout& layout, std::span<const VkDeviceAddress> addresses
) noexcept {
    PushHeapFrameAddresses(cmd, layout.UsedFrameAddresses(), addresses);
}

inline void PushHeapIndex(VkCommandBuffer cmd, uint32_t offset, uint32_t index) noexcept {
    PushData(cmd, offset, index);
}

template <ShaderProgram... Modules, typename T>
void PushHeapData(VkCommandBuffer cmd, const T& value) noexcept {
    static_assert(sizeof...(Modules) > 0, "name the shader module(s) this push struct is written for: PushHeapData<Shaders::Modules::X>(...)");
    static_assert(
        PushConstantLayoutMatchesAll<T, Modules...>(),
        "the push struct is not the push-constant block the named shader module(s) declare: same members, same offsets, same sizes, or it is not the same struct"
    );
    PushData(cmd, 0, value);
}

struct AsAddressWrite {
    VkDeviceAddress address = 0;
};

namespace TemplatedDetail {

template <typename T>
[[nodiscard]] constexpr auto BorrowedSliceOf(const T& img) noexcept -> const ImageSlice& {
    if constexpr (IsTypedImage<T>::value) {
        return img.Raw();
    } else {
        return img;
    }
}

template <typename T>
[[nodiscard]] auto ViewOf(const T& resource) noexcept -> ImageView {
    if constexpr (std::is_same_v<T, ImageWrite>) {
        return resource.view;
    } else if constexpr (IsTypedImage<T>::value) {
        return resource.Raw().View();
    } else if constexpr (requires { resource.View(); }) {
        return resource.View();
    } else if constexpr (requires { resource.image.View(); }) {
        return resource.image.View();
    } else if constexpr (std::is_same_v<T, ImageView>) {
        return resource;
    } else {
        return ImageView {};
    }
}

enum class WriteSource : uint8_t { Image, Buffer, AccelerationStructure, Unknown };

template <typename T>
[[nodiscard]] constexpr auto WriteSourceOf() noexcept -> WriteSource {
    if constexpr (IsTypedImage<T>::value || std::is_same_v<T, ImageSlice> || std::is_same_v<T, ImageWrite> ||
                  std::is_same_v<T, ImageView> || requires { std::declval<const T&>().View(); } ||
                  requires { std::declval<const T&>().image.View(); }) {
        return WriteSource::Image;
    } else if constexpr (std::is_same_v<T, AsAddressWrite>) {
        return WriteSource::AccelerationStructure;
    } else if constexpr (std::is_same_v<T, BufferSlice> || std::is_same_v<T, VkBuffer> || requires(const T& b) {
                             b.Handle();
                             b.Size();
                         }) {
        return WriteSource::Buffer;
    } else {
        return WriteSource::Unknown;
    }
}

template <VkDescriptorType Type>
[[nodiscard]] consteval auto WriteSourceOfDeclaration() noexcept -> WriteSource {
    switch (Type) {
        case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER:
        case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER:
        case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC:
        case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC:
        case VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER:
        case VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER:
            return WriteSource::Buffer;
        case VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE:
        case VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:
        case VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT:
        case VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER:
            return WriteSource::Image;
        case VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR:
            return WriteSource::AccelerationStructure;
        default:
            return WriteSource::Unknown;
    }
}

struct WriteShapeMatchesDeclaration {
    template <typename DeclaredSlot, typename WriteSlot>
    [[nodiscard]] static consteval auto Holds() noexcept -> bool {
        return WriteSourceOfDeclaration<DeclaredSlot::type>() == WriteSourceOf<typename WriteSlot::Payload>();
    }
};

template <typename Arg>
[[nodiscard]] auto WriteHeapBinding(
    const HeapManager& heap, ResourceWriteBatch& batch, uint32_t slot, VkDescriptorType descriptorType, const Arg& arg
) noexcept -> bool {
    using T = std::remove_cvref_t<Arg>;

    constexpr WriteSource source = WriteSourceOf<T>();

    if (descriptorType == VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE || descriptorType == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER ||
        descriptorType == VK_DESCRIPTOR_TYPE_STORAGE_IMAGE || descriptorType == VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT) {
        if constexpr (source != WriteSource::Image) {
            return false;
        } else {
            const ImageView view = ViewOf(arg);
            if (view.Handle() == VK_NULL_HANDLE) {
                if constexpr (IsTypedImage<T>::value || std::is_same_v<T, ImageSlice>) {
                    return BorrowedSliceOf(arg).image == VK_NULL_HANDLE;
                }
                return true;
            }
            if (descriptorType == VK_DESCRIPTOR_TYPE_STORAGE_IMAGE) {
                batch.AddStorageImage(StorageImageSlotID {slot}, view, VK_IMAGE_LAYOUT_GENERAL);
            } else {
                VkImageLayout layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                if constexpr (IsTypedImage<T>::value) {
                    if constexpr (T::layout != VK_IMAGE_LAYOUT_UNDEFINED) {
                        layout = T::layout;
                    }
                } else if constexpr (std::is_same_v<T, ImageWrite>) {
                    layout = arg.layout;
                }
                batch.AddImage(TextureSlotID {slot}, view, layout);
            }
            return true;
        }
    }

    if (descriptorType == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER || descriptorType == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER) {
        if constexpr (source != WriteSource::Buffer) {
            return false;
        } else {
            BufferSlice slice;
            if constexpr (std::is_same_v<T, BufferSlice>) {
                slice = arg;
            } else if constexpr (requires {
                                     arg.Handle();
                                     arg.Size();
                                 }) {
                slice = BufferSlice {arg};
            } else if constexpr (std::is_same_v<T, VkBuffer>) {
                slice.buffer = arg;
            }
            if (!slice.Valid() || slice.Size() == 0) {
                return true;
            }

            if (!slice.address) {
                slice.address = DeviceAddress<> {heap.BufferAddress(slice.buffer)};
            }
            if (descriptorType == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER) {
                batch.AddBuffer(UniformBufferSlotID {slot}, slice);
            } else {
                batch.AddBuffer(StorageBufferSlotID {slot}, slice);
            }
            return true;
        }
    }

    if (descriptorType == VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR) {
        if constexpr (source != WriteSource::AccelerationStructure) {
            return false;
        } else {
            batch.AddAccelerationStructure(AccelerationStructureSlotID {slot}, arg.address);
            return true;
        }
    }

    return false;
}

}

template <typename Declared, typename... Slots>
[[nodiscard]] auto
    HeapManager::WriteHeapParameters(const HeapPassBindings& b, const Slots&... slots) noexcept -> HeapBlockBase {
    static_assert(
        NamesCoverDeclarations<Declared, ResourceBindings, Slots...>(),
        "a descriptor-heap write does not name every resource binding its block declares (<ShaderBindings.hpp>)"
    );
    static_assert(
        NamesAreDeclared<Declared, ResourceBindings, Slots...>(),
        "a descriptor-heap write names a resource binding its block does not declare (<ShaderBindings.hpp>): a typo, or a name written through Vk::Unread"
    );
    static_assert(NamesAreDistinct<Slots...>(), "a descriptor-heap write names one binding twice");
    static_assert(
        DeclarationsSatisfy<Declared, ResourceBindings, TemplatedDetail::WriteShapeMatchesDeclaration, Slots...>(),
        "a descriptor-heap write carries a value the module reads as a different shape of descriptor (<ShaderBindings.hpp>): a buffer where the "
        "binding is an image, an image where it is an acceleration structure"
    );

    constexpr uint32_t kMaxTrackedBindings = 128;
    std::array<bool, kMaxTrackedBindings> named {};
    ZHLN::Assert(b.resources.size() <= kMaxTrackedBindings);

    const auto block = AllocateTransientResourceRange(b.resourceBindingCount, b.lifecycle);
    ZHLN::Assert(
        block.has_value(), "descriptor-heap write: the {} transient partition has no room for a {} slot block (set {}); raise its capacity",
        b.lifecycle == HeapLifecycle::Immediate ? "immediate" : "frame", b.resourceBindingCount, b.setIndex
    );
    if (!block) [[unlikely]] {
        return HeapBlockBase {};
    }
    const uint32_t blockBase = *block;

    ResourceWriteBatch batch;
    const auto         write = [&](const auto& slot) {
        using SlotT = std::remove_cvref_t<decltype(slot)>;

        const auto ordinal = b.FindResourceOrdinal(SlotT::name);
        if (!ordinal) {
            return;
        }
        ZHLN::Assert(
            !named[*ordinal], "descriptor-heap write: binding '{}' of set {} is named twice; the second argument overwrites the first", SlotT::name, b.setIndex
        );
        named[*ordinal] = true;

        const auto& binding = b.resources[*ordinal];
        if (!TemplatedDetail::WriteHeapBinding(*this, batch, blockBase + *ordinal, binding.descriptorType, slot.value)) {
            ZHLN::Assert(
                false, "descriptor-heap write: '{}' cannot supply binding '{}' of set {} (descriptor type {}); wrong kind or missing/mismatched image view metadata", SlotT::name,
                binding.name, b.setIndex, static_cast<int>(binding.descriptorType)
            );
        }
    };
    (write(slots), ...);
    WriteResources(batch);

    uint32_t namedCount = 0;
    for (const bool flag: named) {
        namedCount += flag ? 1U : 0U;
    }
    ZHLN::Assert(
        namedCount == b.resources.size(),
        "descriptor-heap write: {} of {} resource bindings of set {} were named; a transient block has no previous frame's descriptor to fall back on",
        namedCount, b.resources.size(), b.setIndex
    );

    return HeapBlockBase {blockBase};
}

}
