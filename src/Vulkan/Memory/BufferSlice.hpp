// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Vulkan/Header.hpp"

#include <concepts>
#include <type_traits>

#include "Vulkan/Memory/DeviceAddress.hpp"

namespace ZHLN::Vk {

template <typename T>
class TypedBuffer;

template <typename T>
class BufferSpan;

/// A type whose Handle() names a VkBuffer: a buffer, a typed buffer, a bare handle.
///
/// The requirement is on the *type* Handle() returns, not on Handle() existing: `Image`
/// and `ImageSlice` answer it as well, with a VkImage, and a fill or a barrier handed an
/// image should say so at the call site instead of failing somewhere inside the Vulkan
/// headers.
template <typename T>
concept NamesBuffer = requires(const T& value) {
    {
        value.Handle()
    } -> std::same_as<VkBuffer>;
};

struct BufferSlice {
    VkBuffer          buffer  = VK_NULL_HANDLE;
    DeviceAddress<>   address = nullptr;
    VkDeviceSize      offset  = 0;
    VkDeviceSize      size    = 0;

    constexpr BufferSlice() noexcept = default;
    constexpr BufferSlice(VkBuffer b, VkDeviceAddress base, VkDeviceSize off, VkDeviceSize bytes) noexcept:
        buffer(b), address(base), offset(off), size(bytes) {
    }

    /// A buffer names its own address, so a slice never has to be handed one.
    /// The element type is irrelevant here: a slice is bytes and where they live.
    template <typename T>
    BufferSlice(const TypedBuffer<T>& b) noexcept: BufferSlice(b.Handle(), b.Address().Get(), 0, static_cast<VkDeviceSize>(b.Size())) {
    }

    /// A span names its page and where in it the view starts: the slice keeps
    /// the page's base as its address and carries the span's offset, so
    /// slice.Address() is the span's own address. Defined in BufferSpan.hpp,
    /// which is where BufferSpan is complete.
    template <typename T>
    BufferSlice(const BufferSpan<T>& span) noexcept;

    [[nodiscard]] constexpr auto Address() const noexcept -> DeviceAddress<> {
        return address ? address.ByteOffset(offset) : DeviceAddress<> {nullptr};
    }
    [[nodiscard]] constexpr auto Size() const noexcept -> VkDeviceSize {
        return size;
    }
    [[nodiscard]] constexpr auto Valid() const noexcept -> bool {
        return buffer != VK_NULL_HANDLE;
    }
    constexpr explicit operator bool() const noexcept {
        return Valid();
    }
    [[nodiscard]] constexpr auto Subspan(VkDeviceSize relativeOffset, VkDeviceSize bytes = VK_WHOLE_SIZE) const noexcept -> BufferSlice {
        if (relativeOffset > size || relativeOffset > VK_WHOLE_SIZE - offset) {
            return {};
        }
        const VkDeviceSize remaining = size - relativeOffset;
        return {buffer, address.Get(), offset + relativeOffset, bytes == VK_WHOLE_SIZE || bytes > remaining ? remaining : bytes};
    }
};

static_assert(std::is_trivially_copyable_v<BufferSlice>);
static_assert(BufferSlice {VK_NULL_HANDLE, 0x100, 8, 32}.Subspan(10, 5).Address().Get() == 0x112);
static_assert(BufferSlice {VK_NULL_HANDLE, 0x100, 8, 32}.Subspan(10, 5).Size() == 5);
static_assert(BufferSlice {VK_NULL_HANDLE, 0x100, 8, 32}.Subspan(40).Size() == 0);

} // namespace ZHLN::Vk
