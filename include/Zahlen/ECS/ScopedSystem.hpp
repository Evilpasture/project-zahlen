// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/ECS/ScopedSystem.hpp
//
// Move-only RAII registration guard for ISystemScheduler, mirroring
// Zahlen/COM/ScopedService.hpp. Plugins store ScopedSystem fields on their
// IAppLayer instance and call Reset() in OnStop (before SharedLibrary::Close)
// so no callback pointer into an unloaded plugin DSO can survive.

#include <Zahlen/COM/ISystemScheduler.hpp>
#include <Zahlen/Core/COM/Ref.hpp>

#include <cstdint>
#include <memory>
#include <utility>

namespace ZHLN {

class ScopedSystem final {
  public:
    ScopedSystem() noexcept = default;

    ScopedSystem(ISystemScheduler* scheduler, uint64_t token) noexcept
        : _scheduler(token != 0 ? scheduler : nullptr),
          _token(scheduler != nullptr ? token : 0) {
    }

    ScopedSystem(const ScopedSystem&)            = delete;
    ScopedSystem& operator=(const ScopedSystem&) = delete;

    ScopedSystem(ScopedSystem&& other) noexcept
        : _scheduler(std::move(other._scheduler)),
          _token(std::exchange(other._token, 0)),
          _keepAlive(std::move(other._keepAlive)) {
    }

    ScopedSystem& operator=(ScopedSystem&& other) noexcept {
        if (this != &other) {
            Reset();
            _scheduler = std::move(other._scheduler);
            _token     = std::exchange(other._token, 0);
            _keepAlive = std::move(other._keepAlive);
        }
        return *this;
    }

    ~ScopedSystem() noexcept {
        Reset();
    }

    // Registers the chained system spec in `scheduler` and arms this guard.
    // Resets any prior registration held by this guard first.
    [[nodiscard]] auto Register(ISystemScheduler& scheduler, const COM::ChainInNode* specChain) noexcept
        -> COM::Result<void, System::Error> {
        Reset();
        if (specChain == nullptr) {
            return System::Error::NullArgument;
        }
        const auto reg = scheduler.RegisterSystem(specChain);
        if (!reg.HasValue()) {
            return reg.Error();
        }
        _scheduler = COM::Ref<ISystemScheduler>(&scheduler);
        _token     = reg.Value();
        return COM::Success;
    }

    [[nodiscard]] auto Register(ISystemScheduler& scheduler, const System::Spec& spec) noexcept
        -> COM::Result<void, System::Error> {
        return Register(scheduler, COM::InChain(spec));
    }

    auto SetEnabled(bool enabled) noexcept -> bool {
        return Active() ? _scheduler->SetSystemEnabled(_token, enabled) : false;
    }

    // Unregisters the owned token if active and drops the scheduler reference.
    void Reset() noexcept {
        if (_scheduler && _token != 0) {
            (void)_scheduler->UnregisterSystem(_token);
        }
        _token     = 0;
        _scheduler = {};
        _keepAlive.reset();
    }

    // Disarms the guard without unregistering and returns the token. Registrations
    // created by AddSystem own callback userdata; releasing those would leave a
    // dangling pointer, so only raw-spec registrations can be released.
    [[nodiscard]] auto Release() noexcept -> uint64_t {
        if (_keepAlive) return 0;
        _scheduler = {};
        return std::exchange(_token, 0);
    }

    [[nodiscard]] auto Token() const noexcept -> uint64_t {
        return _token;
    }

    // Keeps host-side parameter state alive for as long as the scheduler may
    // invoke the registered callback.
    void KeepAlive(std::shared_ptr<void> state) noexcept {
        _keepAlive = std::move(state);
    }

    [[nodiscard]] auto Active() const noexcept -> bool {
        return _scheduler && _token != 0;
    }

    [[nodiscard]] explicit operator bool() const noexcept {
        return Active();
    }

  private:
    COM::Ref<ISystemScheduler> _scheduler {};
    uint64_t                   _token = 0;
    std::shared_ptr<void>      _keepAlive {};
};

} // namespace ZHLN
