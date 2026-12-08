// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "AudioSystem.hpp"
#include "PrimaryCamera.hpp"
#include <Zahlen/Math/Angles.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/Math/Camera.hpp>
#include <Zahlen/Math/Transform.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <ecs/ECS.hpp>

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
) {
    if (!audio) {
        return; // ECS-only/headless graphs need no audio device.
    }
    auto& device = *audio;

    bool listenerFound = false;
    for (Entity e: query.Entities<Components::AudioListenerComponent>()) {
        auto listener = query.Get<Components::AudioListenerComponent>(e);
        if (listener && listener->isPrimary) {
            auto pos = FVec3::Zero();
            auto dir = FVec3::UnitZ();
            auto up = FVec3::UnitY();

            if (auto wt = query.Get<Components::WorldTransformComponent>(e)) {
                const auto& world = wt->world;
                pos = world.Column(3).XYZ();
                dir = -world.Column(2).XYZ().Normalized();
                up = world.Column(1).XYZ().Normalized();
            } else if (auto t = query.Get<Components::TransformComponent>(e)) {
                const auto rotation = ComposeTransform({}, t->rotation, {1.0f, 1.0f, 1.0f});
                pos = t->position;
                dir = rotation.Column(2).XYZ();
                up = rotation.Column(1).XYZ();
            }

            device.UpdateListener(pos, dir, up, listener->velocity);
            listenerFound = true;
            break;
        }
    }

    // Without a listener entity the audio device listens from the camera
    // entity's pose -- world data, not a service.
    if (!listenerFound) {
        if (const auto primary = ResolvePrimaryCamera(cameraQuery)) {
            const auto& cam   = primary->component->camera;
            const auto  yaw   = cam.yaw.ToRadians();
            const auto  pitch = cam.pitch.ToRadians();
            const FVec3 dir {Cos(yaw) * Cos(pitch), Sin(pitch), Sin(yaw) * Cos(pitch)};
            device.UpdateListener(cam.position, dir.Normalized(), {0.0f, 1.0f, 0.0f});
        }
    }

    auto srcEntities = query.Entities<Components::AudioSourceComponent>();
    auto sources     = query.Raw<Components::AudioSourceComponent>();

    for (size_t i = 0; i < srcEntities.size(); ++i) {
        const Entity                      e   = srcEntities[i];
        Components::AudioSourceComponent& src = sources[i];

        auto pos = FVec3::Zero();
        auto dir = FVec3::Forward();
        if (auto wt = query.Get<Components::WorldTransformComponent>(e)) {
            const auto& world = wt->world;
            pos = world.Column(3).XYZ();
            dir = -world.Column(2).XYZ().Normalized();
        } else if (auto t = query.Get<Components::TransformComponent>(e)) {
            const auto rotation = ComposeTransform({}, t->rotation, {1.0f, 1.0f, 1.0f});
            pos = t->position;
            dir = -rotation.Column(2).XYZ();
        }

        if (src.voiceID != VoiceID {} && !device.IsVoiceValid(src.voiceID)) {
            // A non-looping voice reached end-of-stream naturally; clear the voice ID so it does not re-trigger every frame.
            src.voiceID = VoiceID {};
            if (!src.isLooping) {
                src.playOnStart = false;
            }
        }

        if (src.voiceID == VoiceID {} && src.playOnStart && src.clip.IsValid()) {
            const Audio::Voice desc {
                .bus          = src.bus,
                .playbackMode = src.playbackMode,
                .spatialized  = src.isSpatialized,
                .looping      = src.isLooping,
                .startPaused  = src.isPaused,
                .volume       = src.volume,
                .pitch        = src.pitch,
                .pan          = 0.0f,
                .reverbSend   = src.reverbSend,
                .position     = pos,
                .velocity     = src.velocity,
                .direction    = dir,
                .attenuation  = src.attenuation,
                .occlusion    = src.occlusion,
            };

            // The clip is content-addressed and already cached: the device binds
            // the cached PCM (or decodes the cached bytes for a streamed clip) and
            // this system does no I/O, no path resolution and no copying.
            src.voiceID = device.CreateVoice(src.clip, desc);

            if (src.voiceID != VoiceID {} && !src.isPaused) {
                device.PlayVoice(src.voiceID);
            }
        }

        if (src.voiceID != VoiceID {} && device.IsVoiceValid(src.voiceID)) {
            device.SetVoiceBus(src.voiceID, src.bus);
            device.SetVoiceVolume(src.voiceID, src.volume);
            device.SetVoicePitch(src.voiceID, src.pitch);
            device.SetVoiceLooping(src.voiceID, src.isLooping);
            device.SetVoiceReverbSend(src.voiceID, src.reverbSend);
            device.SetVoiceOcclusion(src.voiceID, src.occlusion);

            if (src.isSpatialized) {
                device.SetVoicePosition(src.voiceID, pos);
                device.SetVoiceDirection(src.voiceID, dir);
                device.SetVoiceVelocity(src.voiceID, src.velocity);
                device.SetVoiceAttenuation(src.voiceID, src.attenuation);
            }

            if (src.isPaused && !device.IsVoicePaused(src.voiceID)) {
                device.PauseVoice(src.voiceID);
            } else if (!src.isPaused && device.IsVoicePaused(src.voiceID)) {
                device.ResumeVoice(src.voiceID);
            }
        }
    }

    device.FlushEvents();
    device.UpdatePlayback(dt.value);
}

} // namespace ZHLN
