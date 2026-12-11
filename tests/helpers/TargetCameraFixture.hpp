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
    const ZHLN::Entity camera = entities.UniqueEntity<ZHLN::Components::MainCameraTagComponent>();
    if (camera) {
        entities.Patch<ZHLN::Components::CameraComponent>(camera, [](ZHLN::Components::CameraComponent& component) {
            component.camera = ZHLN::Camera {};
        });
    }

    ZHLN::CameraRig::Layer layer {};
    const auto started = layer.Start(engine);
    ZHLN::Test::ExpectTrue(started.HasValue());
    return layer;
}

} // namespace ZHLN::Test::Headless
