// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Zahlen/COM/IEventBus.hpp>
#include <Zahlen/Core/COM/Ref.hpp>
#include <Zahlen/Threading/SharedMutex.hpp>

#include <cstddef>
#include <cstdint>

namespace ZHLN::ECS {
class EventBus;
} // namespace ZHLN::ECS

namespace ZHLN::COM {

// Thin COM adapter forwarding IEventBus directly to the engine's single
// World::GetEventBus() (ZHLN::ECS::EventBus). Core C++ systems (including
// InputContext hotplug events) and external COM plugins read and write the
// exact same double-buffered channels.
class EventBusAdapter final : public Implements<EventBusAdapter, IEventBus> {
  public:
    explicit EventBusAdapter(ECS::EventBus* bus) noexcept;
    ~EventBusAdapter() noexcept = default;

    EventBusAdapter(const EventBusAdapter&)            = delete;
    EventBusAdapter& operator=(const EventBusAdapter&) = delete;

    // Clears the borrowed bus pointer before World destruction so retained
    // IEventBus COM references fail safely without dangling.
    void DetachBus() noexcept;

    [[nodiscard]] Result<void> Publish(
        StringView  typeName,
        uint32_t    size,
        uint32_t    alignment,
        uint64_t    layoutHash,
        const void* payload
    ) noexcept override;

    [[nodiscard]] Result<void> PublishBatch(
        StringView            typeName,
        uint32_t              size,
        uint32_t              alignment,
        uint64_t              layoutHash,
        Span<const std::byte> payloads,
        uint32_t              count
    ) noexcept override;

    [[nodiscard]] Result<Span<const std::byte>> ReadEvents(
        StringView typeName,
        uint32_t   size,
        uint32_t   alignment,
        uint64_t   layoutHash
    ) const noexcept override;

    void SwapBuffers() noexcept override;
    void ClearEvents() noexcept override;

    // Ensures channel schema is registered/validated up front (used by
    // ISystemScheduler when registering systems with System::EventAccess entries).
    [[nodiscard]] Result<void> ValidateOrRegisterChannel(
        StringView typeName,
        uint32_t   size,
        uint32_t   alignment,
        uint64_t   layoutHash
    ) noexcept;

  private:
    mutable SharedMutex _lifecycle {};
    ECS::EventBus*      _bus = nullptr;
};

[[nodiscard]] Ref<EventBusAdapter> CreateEventBusAdapter(ECS::EventBus* bus) noexcept;

} // namespace ZHLN::COM
