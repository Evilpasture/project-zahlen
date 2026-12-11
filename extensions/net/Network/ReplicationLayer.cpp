// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

// Host composition for the replication interpolation system. Net::Layer is
// declared by the ZHLN.Network module interface, so its members must be defined
// in a translation unit attached to that module. This file is therefore a
// module implementation unit, not an importing consumer TU; the Systems.hpp
// includes live in its global module fragment.

module;

#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/ISystemScheduler.hpp>
#include <Zahlen/ECS/ScopedSystem.hpp>
#include <Zahlen/ECS/Systems.hpp>
#include <Zahlen/Engine/Components.hpp>

#include <memory>
#include <utility>

module ZHLN.Network;

namespace ZHLN::Net {

struct Layer::Impl {
    ScopedSystem interpolation {};
};

Layer::Layer() noexcept: _impl(std::make_unique<Impl>()) {}
Layer::~Layer() noexcept = default;
Layer::Layer(Layer&&) noexcept = default;
auto Layer::operator=(Layer&&) noexcept -> Layer& = default;

auto Layer::Start(IEngine& engine) noexcept -> bool {
    if (!_impl) {
        return false;
    }
    _impl->interpolation.Reset();
    auto* scheduler = engine.Scheduler();
    if (scheduler == nullptr) {
        return false;
    }
    auto registered = AddSystem<&InterpolateReplicated>(*scheduler, System::Stage::Update);
    if (!registered.has_value()) {
        return false;
    }
    _impl->interpolation = std::move(registered.value());
    return true;
}

void Layer::Stop() noexcept {
    if (_impl) {
        _impl->interpolation.Reset();
    }
}

} // namespace ZHLN::Net
