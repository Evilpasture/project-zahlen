// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Zahlen/ECS/Entity.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <memory>
#include <optional>
#include <type_traits>
#include <utility>

namespace ZHLN {

template <typename CameraComp>
struct ResolvedCamera {
    Entity      entity {};
    CameraComp* component = nullptr;

    [[nodiscard]] constexpr explicit operator bool() const noexcept {
        return entity.IsValid() && component != nullptr;
    }
};

// Resolves the frame's primary camera entity from either ECS::Registry or an
// ECS::Query declaring CameraComponent and const MainCameraTagComponent:
//   1. Prefer entities carrying both MainCameraTagComponent and CameraComponent,
//      breaking multi-tag ties by lowest Entity so selection never depends on
//      SparseSet swap-and-pop order.
//   2. Fall back to untagged CameraComponent entities when no tagged camera
//      exists (again preferring lowest Entity).
//   3. Return std::nullopt when no CameraComponent exists.
template <typename Source>
[[nodiscard]] auto ResolvePrimaryCamera(Source&& source) noexcept {
    using OptRef     = decltype(source.template Get<Components::CameraComponent>(Entity {}));
    using CameraComp = std::remove_reference_t<decltype(*std::declval<OptRef&>())>;
    using Result     = ResolvedCamera<CameraComp>;

    auto selectBest = [&](auto entities) noexcept -> std::optional<Result> {
        std::optional<Result> best;
        for (const Entity entity: entities) {
            auto comp = source.template Get<Components::CameraComponent>(entity);
            if (!comp) {
                continue;
            }
            if (!best || entity < best->entity) {
                best = Result {.entity = entity, .component = std::addressof(*comp)};
            }
        }
        return best;
    };

    if (auto tagged = selectBest(source.template GetEntitiesWith<Components::MainCameraTagComponent>())) {
        return tagged;
    }
    return selectBest(source.template GetEntitiesWith<Components::CameraComponent>());
}

} // namespace ZHLN
