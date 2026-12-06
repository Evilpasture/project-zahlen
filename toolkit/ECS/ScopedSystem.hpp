// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// ECS/ScopedSystem.hpp
//
// Move-only RAII registration guard for COM::ISystemScheduler, mirroring
// Services/ScopedService.hpp. Plugins store ScopedSystem fields on their
// IAppLayer instance and call Reset() in OnStop (before SharedLibrary::Close)
// so no callback pointer into an unloaded plugin DSO can survive.

#include <Zahlen/COM/ISystemScheduler.hpp>
#include <Zahlen/Core/COM/Ref.hpp>

#include <cstdint>
#include <utility>

namespace ZHLN {

class ScopedSystem {
  public:
    ScopedSystem() noexcept = default;
    ~ScopedSystem() noexcept {
        Reset();
    }

    ScopedSystem(const ScopedSystem&)            = delete;
    ScopedSystem& operator=(const ScopedSystem&) = delete;

    ScopedSystem(ScopedSystem&& other) noexcept
        : _scheduler(std::move(other._scheduler))
        , _token(std::exchange(other._token, 0)) {}

    ScopedSystem& operator=(ScopedSystem&& other) noexcept {
        if (this != &other) {
            Reset();
            _scheduler = std::move(other._scheduler);
            _token     = std::exchange(other._token, 0);
        }
        return *this;
    }

    [[nodiscard]] auto Register(COM::ISystemScheduler* scheduler, const COM::ChainInNode* specChain) noexcept
        -> COM::Result<void, COM::System::Error> {
        Reset();
        if (scheduler == nullptr || specChain == nullptr) {
            return COM::System::Error::NullArgument;
        }
        const auto reg = scheduler->RegisterSystem(specChain);
        if (!reg.HasValue()) {
            return reg.Error();
        }
        _scheduler = COM::Ref<COM::ISystemScheduler>(scheduler);
        _token     = reg.Value();
        return COM::Success;
    }

    [[nodiscard]] auto Register(COM::ISystemScheduler* scheduler, const COM::System::Spec& spec) noexcept
        -> COM::Result<void, COM::System::Error> {
        return Register(scheduler, COM::InChain(spec));
    }

    auto SetEnabled(bool enabled) noexcept -> bool {
        return (_scheduler && _token != 0) ? _scheduler->SetSystemEnabled(_token, enabled) : false;
    }

    void Reset() noexcept {
        if (_scheduler && _token != 0) {
            (void)_scheduler->UnregisterSystem(_token);
        }
        _token     = 0;
        _scheduler = {};
    }

    [[nodiscard]] auto Release() noexcept -> uint64_t {
        _scheduler = {};
        return std::exchange(_token, 0);
    }

    [[nodiscard]] auto Token() const noexcept -> uint64_t {
        return _token;
    }

    [[nodiscard]] auto IsRegistered() const noexcept -> bool {
        return _scheduler && _token != 0;
    }

    explicit operator bool() const noexcept {
        return IsRegistered();
    }

  private:
    COM::Ref<COM::ISystemScheduler> _scheduler {};
    uint64_t                        _token = 0;
};

} // namespace ZHLN
