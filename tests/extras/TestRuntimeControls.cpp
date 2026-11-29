// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#include <Animation/Animator.hpp>
#include <Animation/Components.hpp>
#include <Animation/IKControls.hpp>
#include <Animation/Context.hpp>
#include <Animation/AnimationSystem.hpp>
#include <TestsFramework.hpp>
#include <Zahlen/COM/EngineFactory.hpp>
#include <Zahlen/COM/IAssetLibrary.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/IFramePipeline.hpp>
#include <Zahlen/COM/ISimulation.hpp>
#include <Zahlen/ECS/Components.hpp>
#include <Zahlen/HostRunner.hpp>
#include <cmath>
#include <glTF/GLTFAssets.hpp>

namespace {
using namespace ZHLN;
using Test::ExpectEq;
using Test::ExpectTrue;
// CI container and release checkouts clone without Git LFS (`tests/render/Uzi.glb`
// stays a pointer file); fall back to the checked-in non-LFS skinned rig fixture.
auto ReadSkinnedFixture(COM::IAssetLibrary* assets) {
    (void)assets->MountDirectory(ZHLN_PROJECT_ROOT "/tests/render", COM::MountDirectoryOptions {.virtualPrefix = "render"});
    (void)assets->MountDirectory(ZHLN_PROJECT_ROOT "/resources/assets", COM::MountDirectoryOptions {.virtualPrefix = "assets"});
    auto doc = GLTF::Read(*assets, "render/Uzi.glb");
    if (!doc) {
        doc = GLTF::Read(*assets, "assets/ProceduralAnimationBaseRig.glb");
    }
    return doc;
}
auto FirstTimedTrack(const GLTF::Document& doc) -> int32_t {
    for (size_t i = 0; i < doc.animations.size(); ++i) {
        if (doc.animations[i].duration >= 0.25f) {
            return static_cast<int32_t>(i);
        }
    }
    return 0;
}
auto RuntimeEngine(bool animated = true) {
    (void)animated;
    return COM::CreateEngine(COM::InChain(
        COM::AppConfig {.appName = String64("Engine runtime controls"), .logLevel = LogLevel::Quiet},
        COM::WindowConfig {.width = 160, .height = 120, .vsync = false, .headless = true}, COM::RenderConfig {.validationMode = ValidationMode::Off}
    ));
}
struct RuntimeControlsSuite {
    ProcessScope process;
    struct Tests {
        std::expected<void, ErrorCode> plain_engine_has_no_animation_publications() {
            auto made = RuntimeEngine(false);
            if (!ExpectTrue(made.has_value()))
                return {};
            auto& entities = *(*made)->Entities();
            ExpectTrue(!entities.IsEngineComponent(COM::StringView(Reflect::CanonicalTypeName<Animation::AnimatorComponent>())));
            ExpectTrue(!entities.IsEngineComponent(COM::StringView(Reflect::CanonicalTypeName<Animation::AnimatorControlComponent>())));
            ExpectTrue(!entities.IsEngineComponent(COM::StringView(Reflect::CanonicalTypeName<IK::TwoBoneComponent>())));
            return {};
        }

        std::expected<void, ErrorCode> motor_moves_without_host_hooks_or_native_modules() {
            auto made = RuntimeEngine(false);
            if (!ExpectTrue(made.has_value()))
                return {};
            auto       engine   = std::move(*made);
            auto&      entities = *engine->Entities();
            const auto bodyRes  = engine->Simulation()->CreateCharacter(DVec3 {0, 10, 0});
            ExpectTrue(bodyRes.HasValue() && bodyRes.value != Physics::CharacterID {});
            const auto body   = bodyRes.ValueOr(Physics::CharacterID {});
            const auto entity = entities.Spawn(
                Components::CharacterBodyComponent {.bodyID = body}, Components::TransformComponent {},
                Components::CharacterMotorComponent {.desiredVelocity = {4, 0, 0}}
            );
            for (int i = 0; i < 12; ++i)
                ExpectTrue(engine->Tick(1.0f / 60.0f).HasValue());
            const auto position = engine->Simulation()->BodyPosition(body);
            ExpectTrue(position.HasValue());
            if (position.HasValue())
                ExpectTrue(position.value.x > 0.05);
            const auto* state = entities.Get<Components::CharacterMotorStateComponent>(entity);
            if (ExpectTrue(state != nullptr)) {
                ExpectTrue(state->velocity.x > 0);
                ExpectTrue(state->velocity.y < 0);
            }
            auto* motor            = entities.Get<Components::CharacterMotorComponent>(entity);
            motor->desiredVelocity = {};
            motor->jumpRequested   = true; // airborne jumps are consumed, not queued
            for (int i = 0; i < 12; ++i)
                ExpectTrue(engine->Tick(1.0f / 60.0f).HasValue());
            motor = entities.Get<Components::CharacterMotorComponent>(entity);
            ExpectTrue(!motor->jumpRequested);
            state = entities.Get<Components::CharacterMotorStateComponent>(entity);
            if (ExpectTrue(state != nullptr))
                ExpectTrue(std::abs(state->velocity.x) < 0.01f);
            engine->ClearScene();
            ExpectTrue(!engine->Simulation()->BodyPosition(body).HasValue());
            ExpectTrue(entities.Get<Components::CharacterMotorStateComponent>(entity) == nullptr);
            return {};
        }
        std::expected<void, ErrorCode> real_skinned_prefab_evaluates_with_explicit_animation_extension() {
            Test::SetTimeout(180);
            auto made = RuntimeEngine();
            if (!ExpectTrue(made.has_value()))
                return {};
            auto engine   = std::move(*made);
            auto document = ReadSkinnedFixture(engine->Assets());
            if (!ExpectTrue(document.has_value()))
                return {};
            ExpectTrue(!document->animations.empty());
            auto asset = GLTF::Upload(*engine->Assets(), *engine->Graphics(), *document, {.buildBLAS = false, .buildColliders = false});
            if (!ExpectTrue(asset.has_value()))
                return {};
            const auto partsRes = engine->Assets()->Instantiate(asset->hash, COM::SpawnAnimationDesc {});
            if (!ExpectTrue(partsRes.has_value() && !partsRes->empty()))
                return {};
            const auto& parts   = *partsRes;
            auto&      entities = *engine->Entities();
            const auto root     = parts.front();
            if (auto* camera = entities.GetSingleton<Components::CameraComponent>()) {
                camera->camera.position = {0, 1, 2.5f};
                camera->camera.yaw      = DegF {-90};
                camera->camera.pitch    = DegF {0};
            }
            Animation::Context animCtx {};
            const int32_t track = FirstTimedTrack(*document);
            ExpectTrue(Animator::Play(entities, root, track));
            for (int i = 0; i < 3; ++i) {
                Animation::Step(*engine, animCtx, 1.0f / 60.0f); ExpectTrue(engine->Tick(1.0f / 60.0f).HasValue());
            }
            const auto* animator = entities.Get<Animation::AnimatorComponent>(root);
            if (ExpectTrue(animator != nullptr)) {
                ExpectTrue(animator->animationID.IsValid());
                ExpectTrue(animator->currentTrackTime > 0.0f);
            }
            bool skinningUploaded = false;
            for (const auto entity: parts) {
                if (const auto* skeleton = entities.Get<Components::SkeletalMeshComponent>(entity))
                    skinningUploaded |= skeleton->skinnedScratch != BufferID {} && skeleton->scratchVertexCount > 0;
                if (const auto* mesh = entities.Get<Components::MeshComponent>(entity))
                    ExpectTrue(std::isfinite(mesh->cullRadius) && mesh->cullRadius < 20.0f);
            }
            ExpectTrue(skinningUploaded);
            // Paused playback must not advance and explicit seeks are consumed.
            ExpectTrue(Animator::Speed(entities, root, 0));
            ExpectTrue(Animator::Seek(entities, root, 0.125f));
            Animation::Step(*engine, animCtx, 1.0f / 60.0f); ExpectTrue(engine->Tick(1.0f / 60.0f).HasValue());
            animator = entities.Get<Animation::AnimatorComponent>(root);
            if (ExpectTrue(animator != nullptr))
                ExpectTrue(std::abs(animator->currentTrackTime - 0.125f) < 0.0001f);
            engine->ClearScene();
            Animation::Sync(*engine->Entities(), animCtx);
            ExpectTrue(!entities.IsAlive(root));
            // Reuse the retained cache after scene reset; the old generational
            // animation must not be reused by the newly created instance.
            const auto recreated = engine->Assets()->Instantiate(asset->hash, COM::SpawnAnimationDesc {});
            ExpectTrue(recreated.has_value() && !recreated->empty());
            Animation::Step(*engine, animCtx, 1.0f / 60.0f); ExpectTrue(engine->Tick(1.0f / 60.0f).HasValue());
            return {};
        }
        std::expected<void, ErrorCode> real_skinned_simulation_stage_evaluates_and_recreates_without_presentation() {
            Test::SetTimeout(60);
            auto made = RuntimeEngine();
            if (!ExpectTrue(made.has_value()))
                return {};
            auto engine   = std::move(*made);
            auto pipeline = engine.cast<COM::IFramePipeline>();
            if (!ExpectTrue(bool(pipeline)))
                return {};
            auto document = ReadSkinnedFixture(engine->Assets());
            if (!ExpectTrue(document.has_value()))
                return {};
            ExpectTrue(!document->animations.empty());
            auto asset = GLTF::Upload(*engine->Assets(), *engine->Graphics(), *document, {.buildBLAS = false, .buildColliders = false});
            if (!ExpectTrue(asset.has_value()))
                return {};
            auto&      entities = *engine->Entities();
            const auto partsRes = engine->Assets()->Instantiate(asset->hash, COM::SpawnAnimationDesc {});
            if (!ExpectTrue(partsRes.has_value() && !partsRes->empty()))
                return {};
            const auto root = partsRes->front();
            Animation::Context animCtx {};
            const int32_t track = FirstTimedTrack(*document);
            ExpectTrue(Animator::Play(entities, root, track));
            const auto advance = [&] {
                ExpectTrue(pipeline->AdvanceFrame(1.0f / 60).HasValue());
                Animation::Step(*engine, animCtx, 1.0f / 60.0f);
                ExpectTrue(pipeline->CancelFrame().HasValue());
            };
            for (int i = 0; i < 12; ++i)
                advance();
            Animator::PlaybackSnapshot state;
            { auto s = Animator::Read(entities, root); ExpectTrue(s.has_value()); state = *s; }
            ExpectTrue(state.time > 0);
            const auto* runtime = entities.Get<Animation::AnimatorComponent>(root);
            if (!ExpectTrue(runtime && runtime->animationID.IsValid()))
                return {};
            const auto firstHandle = runtime->animationID;
            ExpectTrue(Animator::Speed(entities, root, 0));
            ExpectTrue(Animator::Seek(entities, root, .125f));
            advance();
            { auto s = Animator::Read(entities, root); ExpectTrue(s.has_value()); state = *s; }
            ExpectTrue(std::abs(state.time - .125f) < .0001f);
            runtime = entities.Get<Animation::AnimatorComponent>(root);
            ExpectTrue(runtime && runtime->animationID == firstHandle);
            engine->ClearScene();
            Animation::Sync(*engine->Entities(), animCtx);
            ExpectTrue(!entities.IsAlive(root));
            const auto recreated = engine->Assets()->Instantiate(asset->hash, COM::SpawnAnimationDesc {});
            if (!ExpectTrue(recreated.has_value() && !recreated->empty()))
                return {};
            ExpectTrue(Animator::Play(entities, recreated->front(), track));
            advance();
            runtime = entities.Get<Animation::AnimatorComponent>(recreated->front());
            ExpectTrue(runtime && runtime->animationID.IsValid() && runtime->animationID != firstHandle);
            // This is a separate simulation-stage gate, not a replacement for
            // the retained full rendered skinning workload above.
            return {};
        }
        std::expected<void, ErrorCode> animator_helpers_preserve_runtime_handle_and_refuse_bad_controls() {
            auto made = RuntimeEngine();
            if (!ExpectTrue(made.has_value()))
                return {};
            auto       engine   = std::move(*made);
            Animation::Context animCtx {};
            auto&      entities = *engine->Entities();
            const auto plain    = entities.CreateEntity();
            ExpectTrue(!Animator::Play(entities, plain, 0));
            const auto root = entities.Spawn(Animation::AnimatorComponent {.currentTrackIdx = 2, .currentTrackTime = 3.5f});
            ExpectTrue(Animator::Attach(entities, root));
            Animator::PlaybackSnapshot snapshot;
            { auto s = Animator::Read(entities, root); ExpectTrue(s.has_value()); snapshot = *s; }
            ExpectEq(snapshot.trackIndex, 2);
            ExpectEq(snapshot.time, 3.5f);
            ExpectTrue(!Animator::Play(entities, root, -2));
            ExpectTrue(!Animator::Seek(entities, root, -1));
            ExpectTrue(Animator::Play(entities, root, 1, 0.2f, false));
            ExpectTrue(Animator::Speed(entities, root, 0));
            ExpectTrue(Animator::Seek(entities, root, 0.25f));
            Animation::Step(*engine, animCtx, 1.0f / 60.0f); ExpectTrue(engine->Tick(1.0f / 60.0f).HasValue());
            { auto s = Animator::Read(entities, root); ExpectTrue(s.has_value()); snapshot = *s; }
            ExpectEq(snapshot.trackIndex, 1);
            ExpectEq(snapshot.time, 0.25f);
            ExpectEq(snapshot.speed, 0.0f);
            IK::TwoBoneComponent ik;
            ExpectTrue(ik.AddChain(IK::TwoBoneChain {.upperNodeIndex = 0, .lowerNodeIndex = 1, .endNodeIndex = 2}));
            ExpectTrue(Animator::SetIK(entities, root, ik));
            ik.chains[0].weight = 2;
            ExpectTrue(!Animator::SetIK(entities, root, ik));
            ExpectEq(entities.Get<IK::TwoBoneComponent>(root)->chains[0].weight, 1.0f);
            Animator::Detach(entities, root);
            ExpectTrue(entities.Get<Animation::AnimatorComponent>(root) != nullptr);
            ExpectTrue(entities.Get<Animation::AnimatorControlComponent>(root) == nullptr);
            engine->ClearScene();
            Animation::Sync(*engine->Entities(), animCtx);
            ExpectTrue(!Animator::Read(entities, root).has_value());
            return {};
        }
        std::expected<void, ErrorCode> playback_and_ik_controls_use_published_typed_storage() {
            auto made = RuntimeEngine();
            if (!ExpectTrue(made.has_value()))
                return {};
            auto  engine   = std::move(*made);
            auto& entities = *engine->Entities();
            ExpectTrue(!entities.IsEngineComponent(COM::IEntities::ComponentName<Animation::AnimatorControlComponent>()));
            ExpectTrue(!entities.IsEngineComponent(COM::IEntities::ComponentName<IK::TwoBoneComponent>()));
            IK::TwoBoneComponent ik;
            ExpectTrue(ik.AddChain(IK::TwoBoneChain {.upperNodeIndex = 0, .lowerNodeIndex = 1, .endNodeIndex = 2}));
            Animation::Context animCtx {};
            const auto root = entities.Spawn(
                Animation::AnimatorComponent {},
                Animation::AnimatorControlComponent {.trackIndex = 3, .playbackSpeed = 0.5f, .seekTime = 1.25f, .seekRequested = true}, ik
            );
            Animation::Step(*engine, animCtx, 1.0f / 60.0f); ExpectTrue(engine->Tick(1.0f / 60.0f).HasValue());
            const auto* animator = entities.Get<Animation::AnimatorComponent>(root);
            const auto* control  = entities.Get<Animation::AnimatorControlComponent>(root);
            if (ExpectTrue(animator && control)) {
                ExpectEq(animator->currentTrackIdx, 3);
                ExpectEq(animator->currentPlaybackSpeed, 0.5f);
                ExpectEq(animator->currentTrackTime, 1.25f);
                ExpectTrue(!control->seekRequested);
            }
            ExpectTrue(entities.GetRaw(root, COM::IEntities::ComponentName<IK::TwoBoneComponent>()) != nullptr);
            return {};
        }
    };
};
} // namespace
