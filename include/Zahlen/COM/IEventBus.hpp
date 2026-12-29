// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/COM/IEventBus.hpp
//
// Thread-safe, double-buffered typed COM event channel registry owned by
// IEngine. Independent plugins publish and read fixed-layout POD events keyed
// by CanonicalTypeName<E>() + size + alignment + recursive leaf LayoutHash<E>()
// without knowing each other exists.
//
// Frame semantics:
//   * Publish / PublishBatch append to each channel's write buffer
//     (synchronized per channel for concurrent parallel writers).
//   * SwapBuffers() runs once at the start of every Engine frame (AdvanceFrame
//     / Tick), moving each channel's write buffer to its immutable read buffer
//     and clearing the prior read buffer while retaining allocated capacity.
//   * ReadEvents returns a borrowed byte span into the current frame's
//     immutable read buffer -- valid until the next SwapBuffers() or
//     ClearEvents() call, even while writers concurrently publish next-frame
//     events on the same channel.

#include <Zahlen/Core/COM/Contract.hpp>
#include <Zahlen/Core/COM/IObject.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <Zahlen/Core/COM/Types.hpp>
#include <Zahlen/Core/Reflection/CanonicalName.hpp>
#include <Zahlen/Core/Reflection/LayoutHash.hpp>

#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace ZHLN {

template <typename E>
concept Event = std::is_standard_layout_v<E> && std::is_trivially_copyable_v<E>;

struct IEventBus : COM::IObject {
    // Appends one event payload of `size` bytes to the channel's write buffer.
    // Auto-registers the channel on first publish; subsequent publishes validate
    // exact size, alignment, and non-zero layoutHash (Error::LayoutMismatch on drift).
    [[nodiscard]] virtual COM::Result<void> Publish(
        COM::StringView  typeName,
        uint32_t    size,
        uint32_t    alignment,
        uint64_t    layoutHash,
        const void* payload
    ) noexcept = 0;

    // Appends `count` contiguous packed elements (payloads.size == size * count)
    // to the channel's write buffer under a single channel lock.
    [[nodiscard]] virtual COM::Result<void> PublishBatch(
        COM::StringView            typeName,
        uint32_t              size,
        uint32_t              alignment,
        uint64_t              layoutHash,
        COM::Span<const std::byte> payloads,
        uint32_t              count
    ) noexcept = 0;

    // Borrows the current frame's immutable read buffer for `typeName`.
    // Returns an empty span if the channel has never been published or has no
    // events in the active read buffer. Fails with Error::LayoutMismatch if the
    // channel was registered with a different size, alignment, or layoutHash.
    [[nodiscard]] virtual COM::Result<COM::Span<const std::byte>> ReadEvents(
        COM::StringView typeName,
        uint32_t   size,
        uint32_t   alignment,
        uint64_t   layoutHash
    ) const noexcept = 0;

    // Promotes all channels' write buffers to their read buffers and resets the
    // previous read buffers (retaining allocations). Invoked automatically at
    // the start of each AdvanceFrame / Tick; ignored while a graph is executing.
    virtual void SwapBuffers() noexcept = 0;

    // Clears both read and write buffers across all channels while retaining
    // channel schemas and backing allocations.
    virtual void ClearEvents() noexcept = 0;

    // --- Consumer-TU typed ergonomics ---------------------------------------

    template <typename E>
    [[nodiscard]] static consteval auto EventName() noexcept -> COM::StringView {
        return Reflect::CanonicalTypeName<E>();
    }

    template <Event E>
    auto Publish(const E& event) noexcept -> COM::Result<void> {
        return Publish(
            EventName<E>(),
            static_cast<uint32_t>(sizeof(E)),
            static_cast<uint32_t>(alignof(E)),
            Reflect::LayoutHash<E>(),
            &event
        );
    }

    template <Event E>
    auto PublishBatch(COM::Span<const E> events) noexcept -> COM::Result<void> {
        if (events.size() == 0) {
            return COM::Success;
        }
        if (events.data() == nullptr) {
            return COM::Error::NullArgument;
        }
        return PublishBatch(
            EventName<E>(),
            static_cast<uint32_t>(sizeof(E)),
            static_cast<uint32_t>(alignof(E)),
            Reflect::LayoutHash<E>(),
            COM::Span<const std::byte>(reinterpret_cast<const std::byte*>(events.data()), events.size() * sizeof(E)),
            static_cast<uint32_t>(events.size())
        );
    }

    template <Event E>
    [[nodiscard]] auto Read() const noexcept -> COM::Result<COM::Span<const E>> {
        const auto bytes = ReadEvents(
            EventName<E>(),
            static_cast<uint32_t>(sizeof(E)),
            static_cast<uint32_t>(alignof(E)),
            Reflect::LayoutHash<E>()
        );
        if (!bytes.HasValue()) {
            return bytes.Error();
        }
        const COM::Span<const std::byte> raw = bytes.Value();
        if (raw.size() == 0 || raw.data() == nullptr) {
            return COM::Span<const E> {};
        }
        return COM::Span<const E>(reinterpret_cast<const E*>(raw.data()), raw.size() / sizeof(E));
    }

  protected:
    ~IEventBus() = default;
};

static_assert(COM::AuditInterfaceABI<IEventBus>(), "IEventBus violates the COM ABI rules.");

} // namespace ZHLN
