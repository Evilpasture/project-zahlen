// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Zahlen/COM/IServiceRegistry.hpp>
#include <Zahlen/Core/COM/Ref.hpp>
#include <Threading/SharedMutex.hpp>

#include <cstddef>
#include <cstdint>

namespace ZHLN::COM {

// Thread-safe engine-owned implementation of IServiceRegistry.
//
// QueryService copies Ref<IObject> under a shared reader lock and releases
// the lock before invoking QueryInterface(), avoiding lock inversion if a service
// implementation inspects the registry or takes its own mutex. Unregister and
// Clear likewise drop Ref<IObject> outside the exclusive writer lock.
class ServiceRegistry final : public Implements<ServiceRegistry, IServiceRegistry> {
  public:
    ServiceRegistry() noexcept = default;
    ~ServiceRegistry() noexcept;

    ServiceRegistry(const ServiceRegistry&)            = delete;
    ServiceRegistry& operator=(const ServiceRegistry&) = delete;

    [[nodiscard]] Result<uint64_t, ServiceRegistryError> RegisterService(
        InterfaceID          id,
        uint64_t             contractHash,
        IObject*             service,
        ServiceRegisterFlags flags,
        uint64_t             ownerTag
    ) noexcept override;

    void UnregisterService(uint64_t token) noexcept override;
    void UnregisterServicesByOwner(uint64_t ownerTag) noexcept override;

    [[nodiscard]] void* QueryService(InterfaceID id, uint64_t contractHash) const noexcept override;

    [[nodiscard]] bool HasService(InterfaceID id, uint64_t contractHash) const noexcept override;

    void ClearServices() noexcept override;

  private:
    struct Entry {
        uint64_t     token        = 0;
        uint64_t     ownerTag     = 0;
        InterfaceID  id           {};
        uint64_t     contractHash = 0;
        Ref<IObject> service      {};
    };

    [[nodiscard]] bool EnsureCapacity(size_t required) noexcept;

    mutable SharedMutex _mutex     {};
    Entry*              _entries   = nullptr;
    size_t              _size      = 0;
    size_t              _capacity  = 0;
    uint64_t            _nextToken = 1;
};

[[nodiscard]] Ref<IServiceRegistry> CreateServiceRegistry() noexcept;

} // namespace ZHLN::COM
