// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "helpers/HeadlessEngineFixture.hpp"
#include <Camera/TargetCamera.hpp>
#include <Zahlen/COM/IEntities.hpp>

namespace ZHLN::Test::Headless {

[[nodiscard]] inline auto InstallTargetCameraRig(ZHLN::IEngine& engine) -> ZHLN::CameraRig::Layer {
    engine.ClearScene();
    auto& entities = *engine.Entities();
    // Patch is key-safe: a no-op when no main camera exists.
    entities.Patch<ZHLN::Components::CameraComponent>(
        entities.UniqueEntity<ZHLN::Components::MainCameraTagComponent>(),
        [](ZHLN::Components::CameraComponent& component) { component = ZHLN::Components::CameraComponent {}; });

    ZHLN::CameraRig::Layer layer {};
    const auto started = layer.Start(engine);
    ZHLN::Test::ExpectTrue(started.HasValue());
    return layer;
}

} // namespace ZHLN::Test::Headless
