// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Services/ScopedService.hpp
//
// Move-only RAII registration guard for COM::IServiceRegistry. Holds a COM::Ref
// to the registry and the monotonic registration token returned by Register(),
// and unregisters automatically on Reset() or destruction.

#include <Zahlen/COM/IServiceRegistry.hpp>
#include <Zahlen/Core/COM/Ref.hpp>

#include <cstdint>
#include <type_traits>
#include <utility>

namespace ZHLN {

class ScopedService final {
  public:
    ScopedService() noexcept = default;

    ScopedService(COM::IServiceRegistry* registry, uint64_t token) noexcept
        : _registry(token != 0 ? registry : nullptr), _token(registry != nullptr ? token : 0) {
    }

    ScopedService(const ScopedService&)            = delete;
    ScopedService& operator=(const ScopedService&) = delete;

    ScopedService(ScopedService&& other) noexcept
        : _registry(std::move(other._registry)), _token(std::exchange(other._token, 0)) {
    }

    ScopedService& operator=(ScopedService&& other) noexcept {
        if (this != &other) {
            Reset();
            _registry = std::move(other._registry);
            _token    = std::exchange(other._token, 0);
        }
        return *this;
    }

    ~ScopedService() noexcept {
        Reset();
    }

    // Registers `service` under `Iface` in `registry` and arms this guard.
    // Resets any prior registration held by this guard first so re-registering
    // the same interface without ReplaceExisting succeeds cleanly.
    template <typename Iface>
        requires std::is_base_of_v<COM::IObject, Iface>
    [[nodiscard]] auto Register(
        COM::IServiceRegistry&    registry,
        Iface*                    service,
        COM::ServiceRegisterFlags flags = COM::ServiceRegisterFlags::None
    ) noexcept -> COM::Result<void, COM::ServiceRegistryError> {
        Reset();
        const auto token = registry.Register<Iface>(service, flags);
        if (!token.HasValue()) {
            return token.Error();
        }
        _registry = COM::Ref<COM::IServiceRegistry>(&registry);
        _token    = token.Value();
        return COM::Success;
    }

    // Unregisters the owned token if active and drops the registry reference.
    void Reset() noexcept {
        if (_registry && _token != 0) {
            (void) _registry->UnregisterService(_token);
        }
        _token    = 0;
        _registry = {};
    }

    // Disarms the guard without unregistering and returns the token.
    [[nodiscard]] auto Release() noexcept -> uint64_t {
        _registry = {};
        return std::exchange(_token, 0);
    }

    [[nodiscard]] auto Token() const noexcept -> uint64_t {
        return _token;
    }

    [[nodiscard]] auto Active() const noexcept -> bool {
        return _registry && _token != 0;
    }

    [[nodiscard]] explicit operator bool() const noexcept {
        return Active();
    }

  private:
    COM::Ref<COM::IServiceRegistry> _registry {};
    uint64_t                        _token = 0;
};

} // namespace ZHLN
