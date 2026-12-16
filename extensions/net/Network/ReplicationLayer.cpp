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
#include <Zahlen/ECS/Systems.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/Math/Quat.hpp>
#include <Zahlen/Math/Transform.hpp>

#include <algorithm>
#include <memory>
#include <utility>

module ZHLN.Network;

namespace ZHLN::Net {

// Declared component access for the interpolation system: an optional local
// owner, an immutable decoder target and a writable transform. The scheduler
// infers the read/write set from this signature. Module-local on purpose:
// the Query vocabulary stays out of the module interface's GMF (see
// Network.cppm), and only Layer::Start below registers this system.
using ReplicationInterpolationQuery = Query<
    const IdentityComponent*, const InterpolationComponent&, Components::TransformComponent&>;

void InterpolateReplicated(ReplicationInterpolationQuery query, FrameDt dt) noexcept {
    const float clampedDt = std::max(0.0f, dt.value);
    query.Each([&](
        const IdentityComponent* identity, const InterpolationComponent& interp,
        Components::TransformComponent& trans
    ) {
        if (identity != nullptr && identity->isLocalOwner) {
            return;
        }
        const float t = std::min(1.0f, interp.interpolationSpeed * clampedDt);
        trans.position = Lerp(trans.position, interp.targetPosition, t);
        trans.rotation = Slerp(trans.rotation, interp.targetRotation, t);
    });
}

struct Layer::Impl {};

Layer::Layer() noexcept: _impl(std::make_unique<Impl>()) {}
Layer::~Layer() noexcept = default;
Layer::Layer(Layer&&) noexcept = default;
auto Layer::operator=(Layer&&) noexcept -> Layer& = default;

auto Layer::Start(IEngine& engine) noexcept -> bool {
    if (!_impl) {
        return false;
    }
    Stop(&engine);
    auto* scheduler = engine.Scheduler();
    if (scheduler == nullptr) {
        return false;
    }
    return AddSystem<&InterpolateReplicated>(*scheduler, System::Stage::Update, _impl.get()).has_value();
}

void Layer::Stop(IEngine& engine) noexcept {
    Stop(&engine);
}

void Layer::Stop(IEngine* engine) noexcept {
    if (!_impl) {
        return;
    }
    if (auto* scheduler = engine != nullptr ? engine->Scheduler() : nullptr) {
        scheduler->UnregisterOwner(_impl.get());
    }
}

} // namespace ZHLN::Net
