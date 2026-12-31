// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "EventBusAdapter.hpp"

#include <ECS/EventBus.hpp>

#include <new>
#include <span>
#include <string_view>

namespace ZHLN::COM {

namespace {

[[nodiscard]] auto ToView(StringView sv) noexcept -> std::string_view {
    if (sv.data() == nullptr || sv.size() == 0) {
        return {};
    }
    return {sv.data(), sv.size()};
}

[[nodiscard]] auto MapStatus(ECS::RawEventStatus st) noexcept -> Result<void> {
    switch (st) {
        case ECS::RawEventStatus::Ok:             return Success;
        case ECS::RawEventStatus::LayoutMismatch: return Error::LayoutMismatch;
        case ECS::RawEventStatus::InvalidArgument:
        default:                                  return Error::InvalidArgument;
    }
}

} // namespace

EventBusAdapter::EventBusAdapter(ECS::EventBus* bus) noexcept : _bus(bus) {}

void EventBusAdapter::DetachBus() noexcept {
    WriteLockGuard guard(_lifecycle);
    if (_bus != nullptr) {
        _bus->ClearEvents();
        _bus = nullptr;
    }
}

Result<void> EventBusAdapter::ValidateOrRegisterChannel(
    StringView typeName, uint32_t size, uint32_t alignment, uint64_t layoutHash
) noexcept {
    SharedLockGuard guard(_lifecycle);
    if (_bus == nullptr) {
        return Error::InvalidArgument;
    }
    return MapStatus(_bus->EnsureRawChannel(ToView(typeName), size, alignment, layoutHash));
}

Result<void> EventBusAdapter::Publish(
    StringView typeName, uint32_t size, uint32_t alignment, uint64_t layoutHash, const void* payload
) noexcept {
    if (payload == nullptr) {
        return Error::NullArgument;
    }
    SharedLockGuard guard(_lifecycle);
    if (_bus == nullptr) {
        return Error::InvalidArgument;
    }
    return MapStatus(_bus->PublishRaw(ToView(typeName), size, alignment, layoutHash, payload));
}

Result<void> EventBusAdapter::PublishBatch(
    StringView            typeName,
    uint32_t              size,
    uint32_t              alignment,
    uint64_t              layoutHash,
    Span<const std::byte> payloads,
    uint32_t              count
) noexcept {
    if (count > 0 && payloads.data() == nullptr) {
        return Error::NullArgument;
    }
    SharedLockGuard guard(_lifecycle);
    if (_bus == nullptr) {
        return Error::InvalidArgument;
    }
    const std::span<const std::byte> view =
        payloads.data() != nullptr ? std::span<const std::byte>(payloads.data(), payloads.size()) : std::span<const std::byte> {};
    return MapStatus(_bus->PublishBatchRaw(ToView(typeName), size, alignment, layoutHash, view, count));
}

Result<Span<const std::byte>> EventBusAdapter::ReadEvents(
    StringView typeName, uint32_t size, uint32_t alignment, uint64_t layoutHash
) const noexcept {
    SharedLockGuard guard(_lifecycle);
    if (_bus == nullptr) {
        return Error::InvalidArgument;
    }
    const ECS::RawEventReadResult res = _bus->ReadEventsRaw(ToView(typeName), size, alignment, layoutHash);
    if (res.status == ECS::RawEventStatus::LayoutMismatch) {
        return Error::LayoutMismatch;
    }
    if (res.status != ECS::RawEventStatus::Ok) {
        return Error::InvalidArgument;
    }
    if (res.bytes.empty()) {
        return Span<const std::byte> {};
    }
    return Span<const std::byte>(res.bytes.data(), res.bytes.size());
}

void EventBusAdapter::SwapBuffers() noexcept {
    SharedLockGuard guard(_lifecycle);
    if (_bus != nullptr) {
        _bus->SwapBuffers();
    }
}

void EventBusAdapter::ClearEvents() noexcept {
    SharedLockGuard guard(_lifecycle);
    if (_bus != nullptr) {
        _bus->ClearEvents();
    }
}

Ref<EventBusAdapter> CreateEventBusAdapter(ECS::EventBus* bus) noexcept {
    auto* raw = new (std::nothrow) EventBusAdapter(bus);
    return raw != nullptr ? Ref<EventBusAdapter>::Adopt(raw) : Ref<EventBusAdapter> {};
}

} // namespace ZHLN::COM
