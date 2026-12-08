// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Engine-only graph entry point; the audio library exposes AudioContext, not
// engine component queries. Keep Components.hpp out of its public API. No
// AssetManager: the system resolves clip IDs against the device's clip
// cache and never asks an asset store for a path.
#include <audio/Audio.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <ecs/SystemParameters.hpp>

namespace ZHLN {

void AudioSystem(
    ECS::Query<
        const Components::AudioListenerComponent,
        const Components::WorldTransformComponent,
        const Components::TransformComponent,
        Components::AudioSourceComponent&
    >                                             query,
    ZHLN::Optional<AudioContext&>                                                      audio,
    ECS::Query<const Components::CameraComponent, const Components::MainCameraTagComponent> cameraQuery,
    FrameDt                                                                            dt
);

} // namespace ZHLN
