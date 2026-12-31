// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

// Small reference sample showing how Zahlen expects gameplay code to combine:
//   * Reflected App::AddSystem<&Fn> with Query, Commands, EventReader/EventWriter,
//     Local<T>, ActionReader, AudioPost, Simulation, and FrameDt
//   * ISimulation contact and trigger events (restricted to PrePhysics / FixedStep)
//   * CameraRig::Layer following a physics-driven player with reflected input
//   * In-memory PCM WAV audio clips cached once via IAudioDevice::CacheClip
//   * Optional animated glTF rig driven via Animation::AnimatorControlComponent
//   * HostUI overlay driving game state cleanly through components and events
//
// Controls:
//   WASD / Left Stick  Move relative to camera
//   Right Mouse / Wheel Orbit and zoom camera (via CameraRig::Layer)
//   Space / South      Jump
//   R                  Reset player and checkpoints
//   Escape             Quit
//
// Optional CLI flag:
//   --model <path>     Load an animated .glb/.gltf rig for the player entity

#include <App/Zahlen.hpp>
#include "Assets.hpp"
#include "Font.hpp"
#include <Animation/Animator.hpp>
#include <Animation/Components.hpp>
#include <Animation/System.hpp>
#include <Camera/Target.hpp>
#include <Zahlen/Audio/Types.hpp>
#include <Zahlen/Physics/Components.hpp>

namespace ZHLN::Samples::GameplayRef {

// ---------------------------------------------------------------------------
// 1. Constants & procedural audio clip generator
// ---------------------------------------------------------------------------

inline constexpr DVec3       kPlayerSpawnPos {0.0, 1.5, 0.0};
inline constexpr float       kJumpBufferSeconds = 0.12f;
inline constexpr AudioClipID kChimeClip  = HashAudioClipID("gameplay_ref.chime");
inline constexpr AudioClipID kImpactClip = HashAudioClipID("gameplay_ref.impact");

// Builds a mono 16-bit PCM RIFF/WAVE clip in memory so the sample needs no
// external audio files. IAudioDevice::CacheClip decodes it once into PCM.
[[nodiscard]] inline auto MakeToneWav(
    float frequencyHz, float endFrequencyHz, float durationSeconds, float gain = 0.35f, uint32_t sampleRate = 22050
) -> std::vector<std::byte> {
    const uint32_t sampleCount = static_cast<uint32_t>(std::max(durationSeconds, 0.02f) * static_cast<float>(sampleRate));
    const uint32_t dataBytes   = sampleCount * sizeof(int16_t);
    const uint32_t riffSize    = 36u + dataBytes;

    std::vector<std::byte> bytes;
    bytes.reserve(44u + dataBytes);

    auto writeU32 = [&](uint32_t v) {
        bytes.push_back(static_cast<std::byte>((v >> 0u) & 0xFFu));
        bytes.push_back(static_cast<std::byte>((v >> 8u) & 0xFFu));
        bytes.push_back(static_cast<std::byte>((v >> 16u) & 0xFFu));
        bytes.push_back(static_cast<std::byte>((v >> 24u) & 0xFFu));
    };
    auto writeU16 = [&](uint16_t v) {
        bytes.push_back(static_cast<std::byte>((v >> 0u) & 0xFFu));
        bytes.push_back(static_cast<std::byte>((v >> 8u) & 0xFFu));
    };
    auto writeTag = [&](std::string_view tag) {
        for (const char ch : tag) {
            bytes.push_back(static_cast<std::byte>(ch));
        }
    };

    writeTag("RIFF");
    writeU32(riffSize);
    writeTag("WAVE");
    writeTag("fmt ");
    writeU32(16u);                      // PCM fmt chunk size
    writeU16(1u);                       // PCM format
    writeU16(1u);                       // mono
    writeU32(sampleRate);
    writeU32(sampleRate * sizeof(int16_t));
    writeU16(sizeof(int16_t));
    writeU16(16u);
    writeTag("data");
    writeU32(dataBytes);

    float phase = 0.0f;
    for (uint32_t i = 0; i < sampleCount; ++i) {
        const float t        = static_cast<float>(i) / static_cast<float>(sampleCount);
        const float freq     = frequencyHz + (endFrequencyHz - frequencyHz) * t;
        const float envelope = (1.0f - t) * (1.0f - t);
        phase += (2.0f * std::numbers::pi_v<float> * freq) / static_cast<float>(sampleRate);
        const float sample = std::clamp(std::sin(phase) * envelope * gain, -1.0f, 1.0f);
        writeU16(static_cast<uint16_t>(static_cast<int16_t>(sample * 32767.0f)));
    }
    return bytes;
}

// ---------------------------------------------------------------------------
// 2. Reflected input map, POD components, and POD events
// ---------------------------------------------------------------------------

struct PlayerInput {
    static constexpr std::string_view kActionMap = "gameplay_ref";
    static constexpr ActionMapConfig  kDefaultMap {.name = kActionMap, .consumePhysicalInputs = false};

    Axis2DValue move  ZHLN_ANNOTATION(Bind<InputBinding::WASD(), InputBinding::LeftStick2D()> {}) {};
    ActionState jump  ZHLN_ANNOTATION(Bind<InputBinding::Key(KeyCode::Space), InputBinding::GamepadBtn(GamepadButton::South)> {}) {};
    ActionState reset ZHLN_ANNOTATION(Bind<InputBinding::Key(KeyCode::R)> {}) {};
};

struct PlayerTag {
    float moveSpeed  = 7.5f;
    float animSpeed  = 1.0f;
    bool  animPaused = false;
    bool  muted      = false;
};
static_assert(std::is_standard_layout_v<PlayerTag> && std::is_trivially_copyable_v<PlayerTag>);

// Marks the animated glTF root (if --model was supplied) so AnimateWorldSystem
// can drive AnimatorControlComponent without holding a raw entity pointer.
struct PlayerRigTag {
    uint32_t animationCount = 0;
    int32_t  currentTrack   = -1;
};
static_assert(std::is_standard_layout_v<PlayerRigTag> && std::is_trivially_copyable_v<PlayerRigTag>);

struct CheckpointTag {
    uint32_t index     = 0;
    bool     triggered = false;
};
static_assert(std::is_standard_layout_v<CheckpointTag> && std::is_trivially_copyable_v<CheckpointTag>);

struct BeaconPulse {
    float baseY = 0.0f;
    float phase = 0.0f;
};
static_assert(std::is_standard_layout_v<BeaconPulse> && std::is_trivially_copyable_v<BeaconPulse>);

struct CheckpointReachedEvent {
    Entity   player {};
    Entity   checkpoint {};
    FVec3    position {};
    uint32_t checkpointIndex = 0;
};
static_assert(std::is_standard_layout_v<CheckpointReachedEvent> && std::is_trivially_copyable_v<CheckpointReachedEvent>);

struct ContactImpactEvent {
    FVec3 point {};
    float impulse = 0.0f;
};
static_assert(std::is_standard_layout_v<ContactImpactEvent> && std::is_trivially_copyable_v<ContactImpactEvent>);

struct ResetRequestedEvent {
    uint8_t reason = 0; // 1 = keyboard, 2 = UI button
};
static_assert(std::is_standard_layout_v<ResetRequestedEvent> && std::is_trivially_copyable_v<ResetRequestedEvent>);

struct SenseCooldownState {
    float impactCooldown = 0.0f;
};

struct JumpBufferState {
    float bufferTimer = 0.0f;
    bool  wasRising   = false;
};

// ---------------------------------------------------------------------------
// 3. Scheduled systems (registered via App::AddSystem<&Fn>)
// ---------------------------------------------------------------------------

// Stage::PrePhysics: reads virtual actions, computes camera-relative velocity,
// and writes CharacterMotorComponent. Also publishes ResetRequestedEvent on R.
void DrivePlayerSystem(
    Query<const PlayerTag&, Components::CharacterMotorComponent&, const Components::CharacterMotorStateComponent*> players,
    Query<const Components::CameraComponent&, const Components::MainCameraTagComponent&> cameras,
    ActionReader actions,
    EventWriter<ResetRequestedEvent> resetOut,
    Local<JumpBufferState> jump,
    FrameDt dt
) {
    if (!actions) {
        return;
    }
    const PlayerInput input = actions->Read<PlayerInput>();

    if (input.reset.Pressed()) {
        (void)resetOut.Publish(ResetRequestedEvent {.reason = 1});
    }

    const float stepDt = std::isfinite(dt.value) ? std::max(0.0f, dt.value) : 0.0f;
    jump->bufferTimer  = std::max(0.0f, jump->bufferTimer - stepDt);

    bool rising = false;
    players.Each([&](
        const PlayerTag&,
        Components::CharacterMotorComponent&,
        const Components::CharacterMotorStateComponent* state
    ) {
        if (state != nullptr && !state->grounded && state->velocity.y > 0.5f) {
            rising = true;
        }
    });
    if (rising && !jump->wasRising) {
        jump->bufferTimer = 0.0f;
    }
    jump->wasRising = rising;

    if (input.jump.Pressed()) {
        jump->bufferTimer = kJumpBufferSeconds;
    }

    FVec3 camForward {0.0f, 0.0f, -1.0f};
    FVec3 camRight {1.0f, 0.0f, 0.0f};
    cameras.Each([&](const Components::CameraComponent& cam, const Components::MainCameraTagComponent&) {
        FVec3 fwd = cam.Forward();
        fwd.y     = 0.0f;
        if (fwd.LengthSquared() > 1e-4f) {
            camForward = fwd.Normalized();
        }
        FVec3 right = cam.Right();
        right.y     = 0.0f;
        if (right.LengthSquared() > 1e-4f) {
            camRight = right.Normalized();
        }
    });

    players.Each([&](
        const PlayerTag& player,
        Components::CharacterMotorComponent& motor,
        const Components::CharacterMotorStateComponent*
    ) {
        FVec3 wish = camRight * input.move.x + camForward * input.move.y;
        if (wish.LengthSquared() > 1.0f) {
            wish = wish.Normalized();
        }
        motor.desiredVelocity = wish * player.moveSpeed;
        if (wish.LengthSquared() > 1e-4f) {
            const float yaw = std::atan2(wish.x, wish.z);
            motor.desiredFacing = Quat::FromAxisAngle(FVec3 {0.0f, 1.0f, 0.0f}, RadF {yaw});
            motor.driveFacing   = true;
        }
        // Latch with |= so no-substep frames (>60 Hz) never erase a queued jump
        // before CharacterMotorSystem::PreStep consumes it. Defer the grounded
        // check to PreStep, which queries physics.IsCharacterOnGround directly.
        motor.jumpRequested |= (jump->bufferTimer > 0.0f);
    });
}

// Stage::PrePhysics: Simulation is permitted only in PrePhysics or FixedStep.
// Reads ISimulation trigger and contact events, handles ResetRequestedEvent,
// posts cached 3D audio clips, and publishes typed events for downstream systems.
void SensePhysicsSystem(
    Simulation sim,
    Query<const PlayerTag&, const Components::CharacterBodyComponent&> players,
    Query<CheckpointTag&> checkpoints,
    EventReader<ResetRequestedEvent> resetIn,
    EventWriter<CheckpointReachedEvent> reachedOut,
    EventWriter<ContactImpactEvent> impactOut,
    AudioPost audio,
    Local<SenseCooldownState> cooldown,
    FrameDt dt
) {
    if (!sim) {
        return;
    }

    Entity               playerEntity {};
    Physics::CharacterID playerBody {};
    bool                 muted = false;
    players.Each([&](Entity entity, const PlayerTag& tag, const Components::CharacterBodyComponent& body) {
        playerEntity = entity;
        playerBody   = body.bodyID;
        muted        = tag.muted;
    });

    if (const auto resets = resetIn.Read(); resets.HasValue() && !resets.Value().empty()) {
        if (playerBody.IsValid()) {
            sim->SetPose(playerBody, kPlayerSpawnPos);
            sim->SetVelocity(playerBody, FVec3::Zero());
        }
        checkpoints.Each([](CheckpointTag& cp) { cp.triggered = false; });
    }

    cooldown->impactCooldown = std::max(0.0f, cooldown->impactCooldown - dt.value);

    // Sensor overlaps -> CheckpointReachedEvent + 3D chime clip.
    for (const auto& ev : sim->TriggerEvents()) {
        if (ev.type != Physics::ContactType::Added || ev.otherEntity != playerEntity) {
            continue;
        }
        checkpoints.Visit(ev.sensorEntity, [&](CheckpointTag& cp) {
            if (cp.triggered) {
                return;
            }
            cp.triggered = true;
            const FVec3 pos = ev.contactPoint.Cast<float>();
            (void)reachedOut.Publish(CheckpointReachedEvent {
                .player          = playerEntity,
                .checkpoint      = ev.sensorEntity,
                .position        = pos,
                .checkpointIndex = cp.index,
            });
            if (!muted && audio && audio->HasClip(kChimeClip)) {
                audio->PostEvent(AudioEvent {
                    .type     = AudioEventType::OneShot3D,
                    .clip     = kChimeClip,
                    .position = pos,
                    .volume   = 0.8f,
                    .bus      = AudioBus::SFX,
                });
            }
        });
    }

    // Solid collisions -> ContactImpactEvent + throttled 3D thud clip.
    for (const auto& ev : sim->ContactEvents()) {
        if (ev.type != Physics::ContactType::Added || ev.isSensor || ev.impulse < 2.0f) {
            continue;
        }
        const FVec3 pos = ev.contactPoint.Cast<float>();
        (void)impactOut.Publish(ContactImpactEvent {.point = pos, .impulse = ev.impulse});
        if (!muted && cooldown->impactCooldown <= 0.0f && audio && audio->HasClip(kImpactClip)) {
            cooldown->impactCooldown = 0.12f;
            audio->PostEvent(AudioEvent {
                .type     = AudioEventType::OneShot3D,
                .clip     = kImpactClip,
                .position = pos,
                .volume   = std::clamp(ev.impulse * 0.08f, 0.25f, 1.0f),
                .bus      = AudioBus::SFX,
            });
        }
    }
}

// Stage::Update: reacts to events published on the previous frame (IEventBus
// swaps write buffers into read buffers at the start of every frame) and spawns
// auto-expiring point-light bursts through Commands rather than mutating IEntities.
void HandleEventsSystem(
    EventReader<CheckpointReachedEvent> reachedIn,
    EventReader<ContactImpactEvent> impactIn,
    Commands commands
) {
    if (const auto reached = reachedIn.Read(); reached.HasValue()) {
        for (const auto& ev : reached.Value()) {
            std::println("Checkpoint {} reached!", ev.checkpointIndex);
            const Components::TransformComponent xf {.position = ev.position + FVec3 {0.0f, 1.0f, 0.0f}};
            const Mat4x4 world = xf.GetLocalMatrix();
            (void)commands.Spawn(
                xf,
                Components::WorldTransformComponent {.world = world, .previous = world},
                Components::LightComponent {
                    .type      = LightType::Point,
                    .color     = {0.25f, 0.95f, 0.55f},
                    .intensity = 18.0f,
                    .range     = 8.0f,
                },
                Components::LifespanComponent {.remaining = 0.65f, .total = 0.65f, .fadeLight = true}
            );
        }
    }

    if (const auto impacts = impactIn.Read(); impacts.HasValue()) {
        for (const auto& ev : impacts.Value()) {
            const Components::TransformComponent xf {.position = ev.point + FVec3 {0.0f, 0.25f, 0.0f}};
            const Mat4x4 world = xf.GetLocalMatrix();
            (void)commands.Spawn(
                xf,
                Components::WorldTransformComponent {.world = world, .previous = world},
                Components::LightComponent {
                    .type      = LightType::Point,
                    .color     = {1.0f, 0.65f, 0.25f},
                    .intensity = std::clamp(ev.impulse * 1.5f, 4.0f, 16.0f),
                    .range     = 5.0f,
                },
                Components::LifespanComponent {.remaining = 0.30f, .total = 0.30f, .fadeLight = true}
            );
        }
    }
}

// Stage::Update: animates checkpoint beacons and switches optional glTF player
// animation clips through AnimatorControlComponent.
void AnimateWorldSystem(
    Query<BeaconPulse&, Components::TransformComponent&> beacons,
    Query<const PlayerTag&, const Components::CharacterMotorStateComponent*> players,
    Query<Animation::AnimatorControlComponent&, PlayerRigTag&> rigs,
    FrameDt dt
) {
    beacons.Each([&](BeaconPulse& pulse, Components::TransformComponent& xf) {
        pulse.phase += dt.value * 2.2f;
        xf.position.y = pulse.baseY + std::sin(pulse.phase) * 0.18f;
        xf.rotation   = Quat::FromAxisAngle(FVec3 {0.0f, 1.0f, 0.0f}, RadF {pulse.phase * 0.8f});
    });

    float horizontalSpeed = 0.0f;
    float animSpeed       = 1.0f;
    bool  animPaused      = false;
    players.Each([&](const PlayerTag& tag, const Components::CharacterMotorStateComponent* state) {
        animSpeed  = tag.animSpeed;
        animPaused = tag.animPaused;
        if (state != nullptr) {
            const FVec3 v {state->velocity.x, 0.0f, state->velocity.z};
            horizontalSpeed = v.Length();
        }
    });

    rigs.Each([&](Animation::AnimatorControlComponent& control, PlayerRigTag& rig) {
        if (rig.animationCount == 0) {
            return;
        }
        const int32_t desiredTrack = (rig.animationCount > 1 && horizontalSpeed > 0.35f) ? 1 : 0;
        if (desiredTrack != rig.currentTrack) {
            rig.currentTrack      = desiredTrack;
            control.trackIndex    = desiredTrack;
            control.blendDuration = 0.15f;
            control.loop          = true;
            control.seekTime      = 0.0f;
            control.seekRequested = true;
        }
        control.playbackSpeed = animPaused ? 0.0f : animSpeed;
    });
}

// ---------------------------------------------------------------------------
// 4. Application layer (scene setup, optional glTF rig, and HostUI overlay)
// ---------------------------------------------------------------------------

struct Config {
    std::filesystem::path model ZHLN_ANNOTATION(Description<"Optional animated .glb / .gltf player rig"> {});
};

struct HudState {
    float    moveSpeed    = 7.5f;
    float    animSpeed    = 1.0f;
    bool     animPaused   = false;
    bool     muted        = false;
    uint32_t checkpoints  = 0;
    uint32_t solidImpacts = 0;
    uint32_t animTracks   = 0;
    int32_t  activeTrack  = -1;
};

struct GameplayLayer {
    const Config&                  config;
    COM::Ref<IAssetFileProvider>   filesRef;
    std::unique_ptr<HostUI>        hostUI;
    GLTF::Asset                    playerAsset {};
    Entity                         player {};
    Entity                         playerRig {};
    std::string                    mountedDir;
    HudState                       hud {};

    void CacheProceduralAudio(IAudioDevice& audio) const {
        if (!audio.HasClip(kChimeClip)) {
            const auto wav = MakeToneWav(660.0f, 990.0f, 0.25f, 0.35f);
            audio.CacheClip(kChimeClip, COM::Span<const std::byte>(wav.data(), wav.size()), AudioPlaybackMode::Decompressed);
        }
        if (!audio.HasClip(kImpactClip)) {
            const auto wav = MakeToneWav(180.0f, 65.0f, 0.16f, 0.45f);
            audio.CacheClip(kImpactClip, COM::Span<const std::byte>(wav.data(), wav.size()), AudioPlaybackMode::Decompressed);
        }
    }

    auto SpawnOptionalRig(IEngine& engine, Entity parent) -> bool {
        if (config.model.empty() || !filesRef) {
            return false;
        }
        std::string virtualPath = config.model.string();
        if (!filesRef->VirtualFileExists(std::string_view(virtualPath))) {
            const std::filesystem::path hostPath = config.model;
            if (!std::filesystem::exists(hostPath)) {
                std::println(stderr, "Player model '{}' not found; using cylinder primitive.", virtualPath);
                return false;
            }
            const std::filesystem::path dir = hostPath.has_parent_path() ? hostPath.parent_path() : std::filesystem::current_path();
            mountedDir                      = dir.string();
            (void)filesRef->MountDirectory(std::string_view(mountedDir), "gameplay_ref", false);
            virtualPath = "gameplay_ref/" + hostPath.filename().string();
        }
        auto doc = GLTF::Read(*filesRef, virtualPath);
        if (!doc) {
            std::println(stderr, "Failed to decode '{}': {}", virtualPath, doc.error());
            return false;
        }
        auto assets   = engine.Services()->Query<IAssetLibrary>();
        auto uploaded = GLTF::Upload(*assets, *engine.Graphics(), engine.Simulation(), *doc);
        if (!uploaded) {
            std::println(stderr, "Failed to upload '{}': {}", virtualPath, uploaded.error());
            return false;
        }
        const uint32_t animCount = static_cast<uint32_t>(doc->animations.size());
        const auto     spawned   = assets->Instantiate(
            uploaded->id,
            animCount > 0 ? PrefabSpawnFlags::Animate : PrefabSpawnFlags::None
        );
        if (spawned.empty()) {
            return false;
        }
        auto& entities = *engine.Entities();
        playerRig      = spawned.front();
        entities.Attach(playerRig, Components::HierarchyComponent {.parent = parent});
        if (animCount > 0) {
            entities.Attach(
                playerRig,
                Animation::AnimatorComponent {
                    .prefabAsset     = uploaded->id,
                    .currentTrackIdx = 0,
                    .currentLoop     = true,
                }
            );
            entities.Attach(playerRig, PlayerRigTag {.animationCount = animCount, .currentTrack = 0});
            (void)Animator::Play(entities, playerRig, 0, 0.15f, true);
        }
        hud.animTracks = animCount;
        playerAsset    = std::move(*uploaded);
        return true;
    }

    void Start(IEngine& engine) {
        filesRef = engine.Services()->Query<IAssetFileProvider>();
        if (auto* actions = engine.Actions(); actions != nullptr && !actions->HasActionMap(PlayerInput::kActionMap)) {
            actions->ConfigureMap<PlayerInput>();
        }
        if (auto* audio = engine.Audio(); audio != nullptr) {
            CacheProceduralAudio(*audio);
        }

        hostUI = std::make_unique<HostUI>(engine);
        if (filesRef) {
            if (auto font = LoadVendoredFont(*filesRef, *hostUI); !font) {
                std::println(stderr, "Font asset failed to load ({}), using embedded default.", font.error());
            }
        }

        engine.Graphics()->ApplySettings(
            Render::Env::AmbientExposure {2.8f},
            Render::Env::SkyZenith {{0.09f, 0.18f, 0.34f, 1.0f}},
            Render::Env::SkyHorizon {{0.42f, 0.56f, 0.72f, 1.0f}}
        );

        auto& entities = *engine.Entities();
        (void)SpawnPlane(engine, 24.0f, {}, MaterialConfig::Basic({0.24f, 0.28f, 0.33f, 1.0f}), SpawnBody::Static);
        (void)entities.Spawn(
            Components::SunTagComponent {},
            Components::LightComponent {
                .type        = LightType::Sun,
                .color       = {1.0f, 0.96f, 0.88f},
                .intensity   = 28.0f,
                .direction   = FVec3 {0.42f, 1.0f, 0.30f}.Normalized(),
                .castsShadow = true,
            }
        );

        // Dynamic crate drops onto the floor so a solid ContactEvent fires immediately.
        (void)SpawnBox(
            engine, {0.5f, 0.5f, 0.5f},
            Physics::Pose {.position = {3.2, 4.5, 0.0}},
            MaterialConfig::Basic({0.85f, 0.45f, 0.22f, 1.0f}),
            SpawnBody::Dynamic
        );

        // Three sensor checkpoints forming a short loop around spawn.
        const std::array<DVec3, 3> checkpointPositions {{
            {0.0, 0.65, -4.5},
            {4.5, 0.65, -4.5},
            {4.5, 0.65,  0.5},
        }};
        for (uint32_t i = 0; i < checkpointPositions.size(); ++i) {
            const Entity cp = SpawnBox(
                engine, {0.85f, 0.65f, 0.85f},
                Physics::Pose {.position = checkpointPositions[i]},
                MaterialConfig::Basic({0.25f, 0.85f, 0.55f, 1.0f}),
                SpawnBody::Sensor
            );
            entities.AttachMany(
                cp,
                CheckpointTag {.index = i + 1u, .triggered = false},
                BeaconPulse {.baseY = static_cast<float>(checkpointPositions[i].y), .phase = static_cast<float>(i) * 1.4f}
            );
        }

        // Physics-driven player character.
        const auto bodyRes = engine.Simulation()->CreateCharacter(
            Physics::Capsule {.halfHeight = 0.55f, .radius = 0.35f},
            Physics::CharacterBody {.position = kPlayerSpawnPos}
        );
        if (!bodyRes.HasValue()) {
            std::println(stderr, "Could not create player character body.");
            engine.RequestClose();
            return;
        }
        const Components::TransformComponent playerXf {.position = kPlayerSpawnPos.Cast<float>()};
        const Mat4x4 playerWorld = playerXf.GetLocalMatrix();
        player = entities.Spawn(
            playerXf,
            Components::WorldTransformComponent {.world = playerWorld, .previous = playerWorld},
            Components::CharacterBodyComponent {.bodyID = bodyRes.Value()},
            Components::CharacterMotorComponent {.jumpSpeed = 10.0f},
            Components::CharacterMotorStateComponent {},
            Components::AudioListenerComponent {.isPrimary = true},
            PlayerTag {.moveSpeed = hud.moveSpeed, .animSpeed = hud.animSpeed, .animPaused = hud.animPaused, .muted = hud.muted}
        );

        if (!SpawnOptionalRig(engine, player)) {
            entities.Attach(
                player,
                PrimitiveRecipeComponent {
                    .recipe   = PrimitiveRecipe::Cylinder(0.35f, 1.8f),
                    .material = MaterialConfig::Basic({0.32f, 0.62f, 0.94f, 1.0f}),
                    .body     = SpawnBody::None,
                }
            );
        }

        // Follow the player with CameraRig::Layer (registered in Stage::Render).
        if (auto* camera = PrimaryCamera(entities)) {
            camera->position = {0.0f, 4.5f, 9.5f};
            camera->LookAt(kPlayerSpawnPos.Cast<float>());
            entities.Attach(
                PrimaryCameraEntity(entities),
                CameraRig::TargetComponent {
                    .target         = player,
                    .distance       = 8.5f,
                    .targetDistance = 8.5f,
                    .yaw            = DegF {-90.0f},
                    .pitch          = DegF {-18.0f},
                    .targetOffset   = {0.0f, 1.1f, 0.0f},
                    .stiffness      = 10.0f,
                }
            );
        }
    }

    void Tick(IEngine& engine, float dt) {
        if (engine.Actions()->KeyPressed(KeyCode::Escape)) {
            engine.RequestClose();
            return;
        }

        auto& entities = *engine.Entities();

        // Read events emitted by scheduled systems on the previous frame to keep
        // HUD state synchronized without sharing mutable globals across threads.
        if (const auto reached = engine.Events()->Read<CheckpointReachedEvent>(); reached.HasValue()) {
            hud.checkpoints += static_cast<uint32_t>(reached.Value().size());
        }
        if (const auto impacts = engine.Events()->Read<ContactImpactEvent>(); impacts.HasValue()) {
            hud.solidImpacts += static_cast<uint32_t>(impacts.Value().size());
        }
        if (const auto resets = engine.Events()->Read<ResetRequestedEvent>(); resets.HasValue() && !resets.Value().empty()) {
            hud.checkpoints = 0;
        }
        if (playerRig != Entity {}) {
            if (const auto snap = Animator::Read(entities, playerRig)) {
                hud.activeTrack = snap->trackIndex;
            }
        }

        if (IsHeadless(engine) || !hostUI) {
            return;
        }

        const WindowID primary = engine.WindowHost()->PrimaryWindow();
        const Extent2D extent  = engine.WindowHost()->WindowExtent(primary);
        if (extent.width == 0 || extent.height == 0) {
            return;
        }

        hostUI->BeginFrame();
        const auto uiInput = hostUI->ConsumeInput(dt, primary);
        auto       ui      = hostUI->Context().BeginFrame(uiInput);

        bool resetClicked  = false;
        bool settingsDirty = false;
        ui.Box(
            "gameplay_hud",
            GUI::BoxConfig {
                .width        = {.fixed = 270.0f, .fit = false},
                .color        = {0.08f, 0.11f, 0.16f, 0.84f},
                .cornerRadius = {8.0f, 8.0f, 8.0f, 8.0f},
                .padding      = 12.0f,
                .gap          = 8.0f,
                .offsetX      = 16.0f,
                .offsetY      = 16.0f,
            },
            [&] {
                ui.Text("Gameplay Reference", 18.0f, {0.95f, 0.97f, 1.0f, 1.0f});
                ui.Text(std::format("Checkpoints: {}", hud.checkpoints), 14.0f, {0.65f, 0.95f, 0.78f, 1.0f});
                ui.Text(std::format("Solid Impacts: {}", hud.solidImpacts), 14.0f, {1.0f, 0.82f, 0.52f, 1.0f});
                ui.Text(
                    hud.animTracks > 0 ? std::format("Anim Track: {}/{}", hud.activeTrack, hud.animTracks) : std::string("Anim Rig: primitive fallback"),
                    13.0f, {0.78f, 0.84f, 0.92f, 1.0f}
                );
                settingsDirty |= ui.Slider("Move Speed", hud.moveSpeed, 2.0f, 16.0f);
                settingsDirty |= ui.Slider("Anim Speed", hud.animSpeed, 0.0f, 2.5f);
                settingsDirty |= ui.Checkbox("Pause Anim", hud.animPaused);
                settingsDirty |= ui.Checkbox("Mute SFX", hud.muted);
                resetClicked = ui.Button("Reset Run");
                ui.Text("WASD Move | Space Jump | R Reset", 12.0f, {0.68f, 0.74f, 0.82f, 1.0f});
            }
        );

        hostUI->Submit(std::move(ui).End(), primary);

        if (settingsDirty && player != Entity {}) {
            (void)entities.Patch<PlayerTag>(player, [&](PlayerTag& tag) {
                tag.moveSpeed  = hud.moveSpeed;
                tag.animSpeed  = hud.animSpeed;
                tag.animPaused = hud.animPaused;
                tag.muted      = hud.muted;
            });
        }
        if (resetClicked) {
            (void)engine.Events()->Publish(ResetRequestedEvent {.reason = 2});
        }
    }

    void Stop(IEngine& engine) {
        if (!mountedDir.empty() && filesRef) {
            (void)filesRef->UnmountDirectory(std::string_view(mountedDir));
            mountedDir.clear();
        }
        UnloadAsset(*engine.Graphics(), playerAsset);
        filesRef = {};
        hostUI.reset();
    }
};

} // namespace ZHLN::Samples::GameplayRef

auto main(int argc, char* argv[]) -> int {
    using namespace ZHLN::Samples::GameplayRef;
    Config    config {};
    ZHLN::App app(ZHLN::EngineConfig {
        .physics = {.maxBodies = 2048, .maxBodyPairs = 4096, .maxContactConstraints = 4096},
        .appName = "Zahlen :: Gameplay Reference",
    });
    return ZHLN::Main(
        std::move(
            app.WithConfig(config)
                .AddSystem<&DrivePlayerSystem>(ZHLN::System::Stage::PrePhysics)
                .AddSystem<&SensePhysicsSystem>(ZHLN::System::Stage::PrePhysics)
                .AddSystem<&HandleEventsSystem>(ZHLN::System::Stage::Update)
                .AddSystem<&AnimateWorldSystem>(ZHLN::System::Stage::Update)
                .AddLayer(ZHLN::CameraRig::Layer {})
                .AddLayer(GameplayLayer {.config = config})
                .AddLayer(ZHLN::Animation::Layer {})
        ),
        argc, argv
    );
}
