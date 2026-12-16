// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ServiceRegistry.hpp"

#include <new>
#include <utility>
#include <vector>

namespace ZHLN::COM {

ServiceRegistry::~ServiceRegistry() noexcept {
    ClearServices();
}

bool ServiceRegistry::EnsureCapacity(const size_t required) noexcept {
    if (required <= _capacity) {
        return true;
    }
    const size_t nextCapacity = (_capacity == 0) ? 8U : (_capacity * 2U);
    const size_t target       = (nextCapacity >= required) ? nextCapacity : required;
    auto* const  grown        = new (std::nothrow) Entry[target];
    if (grown == nullptr) {
        return false;
    }
    for (size_t i = 0; i < _size; ++i) {
        grown[i] = std::move(_entries[i]);
    }
    delete[] _entries;
    _entries  = grown;
    _capacity = target;
    return true;
}

Result<uint64_t, ServiceRegistryError> ServiceRegistry::RegisterService(
    const InterfaceID          id,
    const uint64_t             contractHash,
    IObject* const             service,
    const ServiceRegisterFlags flags,
    const uint64_t             ownerTag
) noexcept {
    if (service == nullptr) {
        return ServiceRegistryError::NullArgument;
    }

    // Verify interface identity and signature hash unlocked to prevent lock
    // inversion across plugin DSOs.
    void* const probe = service->QueryInterface(id);
    if (probe == nullptr) {
        return ServiceRegistryError::UnsupportedInterface;
    }
    Ref<IObject> verified(service);
    static_cast<IObject*>(probe)->Release();

    uint64_t token = 0;
    {
        WriteLockGuard lock(_mutex);

        const bool allowReplace = HasFlag(flags, ServiceRegisterFlags::ReplaceExisting);
        if (!allowReplace) {
            for (size_t i = _size; i > 0; --i) {
                if (_entries[i - 1].id.high == id.high) {
                    // Leave `verified` to release after `lock` exits.
                    return ServiceRegistryError::AlreadyRegistered;
                }
            }
        }

        if (!EnsureCapacity(_size + 1U)) {
            return ServiceRegistryError::AllocationFailed;
        }

        token = _nextToken++;
        if (token == 0) {
            token = _nextToken++;
        }

        _entries[_size++] = Entry {
            .token        = token,
            .ownerTag     = ownerTag,
            .id           = id,
            .contractHash = contractHash,
            .service      = std::move(verified),
        };
    }

    return token;
}

void ServiceRegistry::UnregisterService(const uint64_t token) noexcept {
    if (token == 0) {
        return;
    }

    Ref<IObject> released {};
    {
        WriteLockGuard lock(_mutex);
        for (size_t i = 0; i < _size; ++i) {
            if (_entries[i].token == token) {
                released = std::move(_entries[i].service);
                for (size_t j = i + 1U; j < _size; ++j) {
                    _entries[j - 1U] = std::move(_entries[j]);
                }
                _entries[--_size] = Entry {};
                break;
            }
        }
    }
    // `released` destructs outside the write lock.
}

void ServiceRegistry::UnregisterServicesByOwner(const uint64_t ownerTag) noexcept {
    if (ownerTag == 0) {
        return;
    }

    std::vector<Ref<IObject>> released;
    {
        WriteLockGuard lock(_mutex);
        size_t         writeIdx = 0;
        for (size_t i = 0; i < _size; ++i) {
            if (_entries[i].ownerTag == ownerTag) {
                released.push_back(std::move(_entries[i].service));
            } else {
                if (writeIdx != i) {
                    _entries[writeIdx] = std::move(_entries[i]);
                }
                ++writeIdx;
            }
        }
        for (size_t i = writeIdx; i < _size; ++i) {
            _entries[i] = Entry {};
        }
        _size = writeIdx;
    }
    // Release in reverse registration order outside the write lock.
    while (!released.empty()) {
        released.pop_back();
    }
}

void* ServiceRegistry::QueryService(const InterfaceID id, const uint64_t contractHash) const noexcept {
    Ref<IObject> candidate {};
    {
        SharedLockGuard lock(_mutex);
        for (size_t i = _size; i > 0; --i) {
            const Entry& entry = _entries[i - 1U];
            if (entry.id.high == id.high) {
                if (entry.contractHash != contractHash) {
                    return nullptr;
                }
                candidate = entry.service;
                break;
            }
        }
    }

    if (!candidate) {
        return nullptr;
    }
    // Verify id.low (InterfaceSignatureHash<T>) in the provider's own DSO with
    // the reader lock released.
    return candidate->QueryInterface(id);
}

bool ServiceRegistry::HasService(const InterfaceID id, const uint64_t contractHash) const noexcept {
    SharedLockGuard lock(_mutex);
    for (size_t i = _size; i > 0; --i) {
        const Entry& entry = _entries[i - 1U];
        if (entry.id.high == id.high) {
            return entry.id.low == id.low && entry.contractHash == contractHash;
        }
    }
    return false;
}

void ServiceRegistry::ClearServices() noexcept {
    Entry* doomed = nullptr;
    size_t count  = 0;
    {
        WriteLockGuard lock(_mutex);
        doomed    = std::exchange(_entries, nullptr);
        count     = std::exchange(_size, 0);
        _capacity = 0;
    }

    // Release in strict reverse registration order outside the write lock.
    while (count > 0) {
        doomed[--count].service = {};
    }
    delete[] doomed;
}

Ref<IServiceRegistry> CreateServiceRegistry() noexcept {
    return Ref<IServiceRegistry>::Adopt(static_cast<IServiceRegistry*>(new (std::nothrow) ServiceRegistry()));
}

} // namespace ZHLN::COM
