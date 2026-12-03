// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#include "EditorSession.hpp"
#include <FreeCam/FreeCam.hpp>
#include <Scene/Scene.hpp>
#include <Zahlen/COM/IActionContext.hpp>
#include <Zahlen/COM/IAssetLibrary.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/IFramePipeline.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/COM/ISimulation.hpp>
#include <Zahlen/Core/COM/Ref.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/Log.hpp>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <string_view>
#include <type_traits>
#include <toml/SceneTOML.hpp>
namespace ZHLN::Editor {
namespace {
constexpr float kLeftPanelWidth = 260, kRightPanelWidth = 320;

// The graphics device and the frame pipeline answer in COM's vocabulary; this
// session answers in SessionError, whose SubsystemFailure promises the reason is
// in the log -- so the typed code is written here, where it still is one.
template <typename E>
    requires std::is_enum_v<E>
[[nodiscard]] auto Refuse(E cause) -> SessionError {
    ZHLN::Log<ZHLN::LogSeverity::Error>(ZHLN::LogChannel {"Editor"}, "{}", COM::FormatError(cause));
    return SessionError::SubsystemFailure;
}

// A capability that is simply absent has no code to carry, so it says so.
[[nodiscard]] inline auto RefuseMissing(std::string_view what) -> SessionError {
    ZHLN::Log<ZHLN::LogSeverity::Error>(ZHLN::LogChannel {"Editor"}, "{}", what);
    return SessionError::SubsystemFailure;
}
}
auto Session::Draw(COM::IEngine& engine, HostUI& hostUI, float dt) -> std::expected<void, SessionError> {
    auto& entities = *engine.Entities();
    auto& gui      = hostUI.Context();
    gui.SetFontAtlas(hostUI.GetFontAtlas());
    ZHLN::GUI::Frame ui = gui.BeginFrame(hostUI.ConsumeInput(dt));

    ui.Box(
        "EditorWorkspace",
        ZHLN::GUI::BoxConfig {
            .width     = {.grow = 1.0f},
            .height    = {.grow = 1.0f},
            .color     = {0.0f, 0.0f, 0.0f, 0.0f}, // Transparent workspace over 3D scene
            .direction = ZHLN::GUI::Direction::Row
        },
        [&]() -> void {
            // Left: Hierarchy panel
            ui.Box(
                "HierarchyPanel",
                ZHLN::GUI::BoxConfig {
                    .width        = {.fixed = kLeftPanelWidth},
                    .height       = {.grow = 1.0f},
                    .color        = {0.07f, 0.09f, 0.13f, 0.95f},
                    .cornerRadius = {0.0f, 0.0f, 0.0f, 0.0f},
                    .padding      = 10.0f,
                    .gap          = 6.0f,
                    .direction    = ZHLN::GUI::Direction::Column
                },
                [&]() -> void { ZHLN::Editor::DrawHierarchyPanel(ui, engine, state, "Hierarchy"); }
            );

            // Center: Viewport overlay toolbar
            ui.Box(
                "CenterViewportOverlay",
                ZHLN::GUI::BoxConfig {
                    .width     = {.grow = 1.0f},
                    .height    = {.grow = 1.0f},
                    .color     = {0.0f, 0.0f, 0.0f, 0.0f}, // Transparent overlay
                    .padding   = 10.0f,
                    .gap       = 8.0f,
                    .direction = ZHLN::GUI::Direction::Column
                },
                [&]() -> void {
                    // Top toolbar in center viewport
                    ui.Box(
                        "ViewportToolbar",
                        ZHLN::GUI::BoxConfig {
                            .width        = {.grow = 0.0f, .fit = true},
                            .height       = {.fixed = 36.0f},
                            .color        = {0.08f, 0.10f, 0.14f, 0.90f},
                            .cornerRadius = {6.0f, 6.0f, 6.0f, 6.0f},
                            .padding      = 8.0f,
                            .gap          = 12.0f,
                            .direction    = ZHLN::GUI::Direction::Row,
                            .alignMain    = ZHLN::GUI::Alignment::Center,
                            .alignCross   = ZHLN::GUI::Alignment::Center
                        },
                        [&]() -> void { ui.Checkbox("Simulate", simulationRunning); }
                    );
                }
            );

            // Right: Inspector panel
            ui.Box(
                "InspectorPanel",
                ZHLN::GUI::BoxConfig {
                    .width        = {.fixed = kRightPanelWidth},
                    .height       = {.grow = 1.0f},
                    .color        = {0.07f, 0.09f, 0.13f, 0.95f},
                    .cornerRadius = {0.0f, 0.0f, 0.0f, 0.0f},
                    .padding      = 10.0f,
                    .gap          = 6.0f,
                    .direction    = ZHLN::GUI::Direction::Column
                },
                [&]() -> void { ZHLN::Editor::DrawInspectorPanel(ui, entities, state, "Inspector"); }
            );
        }
    );

    hostUI.Submit(std::move(ui).End());
    return {};
}
void Session::ReleaseFallbackMeshes(COM::IEngine& engine) {
    auto&          graphics = *engine.Graphics();
    const uint64_t gen      = engine.DeviceGeneration();
    for (auto& [key, entry]: _fallbackMeshes) {
        (void)key;
        if (entry.mesh != MeshID {} && entry.generation == gen) {
            graphics.UnregisterMesh(entry.assetID);
            graphics.DestroyMesh(entry.mesh);
        }
    }
    _fallbackMeshes.clear();
}
auto Session::RefreshPrimitives(COM::IEngine& engine) -> std::expected<void, SessionError> {
    auto&          entities = *engine.Entities();
    auto&          graphics = *engine.Graphics();
    const uint64_t gen      = engine.DeviceGeneration();
    std::erase_if(_materials, [&](const auto& entry) {
        return !entities.IsAlive(Entity::Unpack(entry.first)) || entities.Get<Components::PendingDestroy>(Entity::Unpack(entry.first));
    });
    std::erase_if(_fallbackMeshes, [&](auto& entry) {
        const Entity entity = Entity::Unpack(entry.first);
        if (entities.IsAlive(entity) && !entities.Get<Components::PendingDestroy>(entity))
            return false;
        if (entry.second.mesh != MeshID {} && entry.second.generation == gen) {
            graphics.UnregisterMesh(entry.second.assetID);
            graphics.DestroyMesh(entry.second.mesh);
        }
        return true;
    });
    for (auto entity: entities.EntitiesWith<Components::SceneSourceComponent>()) {
        auto source = *entities.Get<Components::SceneSourceComponent>(entity);
        if (source.shape == Scene::ShapeKind::Prefab || source.shape == Scene::ShapeKind::Empty || entities.Get<Components::PendingDestroy>(entity))
            continue;
        auto* binding = entities.Get<Components::MeshComponent>(entity);
        if (!binding)
            continue;
        auto it = _materials.find(entity.Pack());
        if (it == _materials.end()) {
            Scene::Material initial;
            if (auto* authored = entities.Get<Scene::AuthoringComponent>(entity))
                initial = authored->material;
            it = _materials.emplace(entity.Pack(), initial).first;
        }
        auto material = graphics.FindMaterial(binding->materialAsset);
        if (material.HasValue()) {
            it->second.baseColor = material.Value().baseColor;
            it->second.roughness = material.Value().roughness;
            it->second.metallic  = material.Value().metallic;
            it->second.emissive  = material.Value().emissive;
        }
        if (auto* pbr = entities.Get<Components::PBRComponent>(entity)) {
            it->second.roughness = pbr->roughness;
            it->second.metallic  = pbr->metallic;
        }
        if (!graphics.FindMesh(binding->meshAsset).HasValue()) {
            auto& fallback = _fallbackMeshes[entity.Pack()];
            if (fallback.generation != gen) {
                fallback.mesh = {};
            }
            if (fallback.mesh == MeshID {}) {
                COM::Result<MeshID> result = COM::Error::InvalidArgument;
                switch (source.shape) {
                    case Scene::ShapeKind::Box:
                        result = graphics.CreateMesh(COM::InChain(COM::BoxMeshDesc {.halfExtents = source.halfExtents}), _buildBLAS);
                        break;
                    case Scene::ShapeKind::Plane:
                        result = graphics.CreateMesh(COM::InChain(COM::PlaneMeshDesc {.extent = source.extent}), _buildBLAS);
                        break;
                    case Scene::ShapeKind::Sphere:
                        result = graphics.CreateMesh(COM::InChain(COM::SphereMeshDesc {.radius = source.extent}), _buildBLAS);
                        break;
                    case Scene::ShapeKind::Cylinder:
                        result = graphics.CreateMesh(
                            COM::InChain(COM::CylinderMeshDesc {.radius = source.extent, .height = source.halfExtents.y * 2}), _buildBLAS
                        );
                        break;
                    case Scene::ShapeKind::Cone:
                        result = graphics.CreateMesh(
                            COM::InChain(COM::ConeMeshDesc {.radius = source.extent, .height = source.halfExtents.y * 2}), _buildBLAS
                        );
                        break;
                    default:
                        break;
                }
                if (!result.HasValue())
                    return std::unexpected(Refuse(result.Error()));
                fallback = {.assetID = binding->meshAsset, .mesh = result.Value(), .generation = gen};
            }
            if (const auto reg = graphics.RegisterMesh(binding->meshAsset, fallback.mesh); !reg.HasValue())
                return std::unexpected(Refuse(reg.Error()));
        }
        if (!material.HasValue()) {
            const auto& saved = it->second;
            const auto  reg   = graphics.RegisterMaterial(
                binding->materialAsset,
                COM::MaterialConfig {
                    .baseColor = saved.baseColor,
                    .emissive  = saved.emissive,
                    .metallic  = saved.metallic,
                    .roughness = saved.roughness,
                    .alphaMode = saved.baseColor.w < 1.0f ? COM::AlphaMode::Blend : COM::AlphaMode::Opaque,
                }
            );
            if (!reg.HasValue())
                return std::unexpected(Refuse(reg.Error()));
        }
    }
    return {};
}
Session::~Session() {
    if (_engine)
        Stop(*_engine.Get());
}
auto Session::Start(COM::IEngine& engine, bool buildBLAS) -> std::expected<void, SessionError> {
    if (_engine.Get() == &engine && _started)
        return {};
    if (_engine)
        Stop(*_engine.Get());
    _engine           = COM::Ref<COM::IEngine>(&engine);
    _buildBLAS        = buildBLAS;
    _previousViewport = engine.Graphics()->Viewport();
    auto camera       = engine.Entities()->SingletonEntity<Components::MainCameraTagComponent>();
    if (!camera.HasValue() || !engine.Entities()->Get<Components::CameraComponent>(camera.Value()))
        return std::unexpected(SessionError::MissingCamera);
    if (auto ready = RefreshPrimitives(engine); !ready)
        return ready;
    _started = true;
    return {};
}
auto Session::SpawnShape(COM::IEngine& engine, int kind, FVec3 position) -> std::expected<Entity, SessionError> {
    if (!_started || _engine.Get() != &engine)
        return std::unexpected(SessionError::NotStarted);
    if (kind < 0 || kind > 4 || !std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z))
        return std::unexpected(SessionError::InvalidArgument);
    const Physics::Pose pose {.position = position.Cast<double>()};
    auto&       assets  = *engine.Assets();
    Entity created {};
    switch (kind) {
        case 0:
            created = assets.SpawnVisualRaw(COM::InChain(COM::BoxMeshDesc {.halfExtents = {.5f, .5f, .5f}}, pose), _buildBLAS);
            break;
        case 1:
            created = assets.SpawnVisualRaw(COM::InChain(COM::PlaneMeshDesc {.extent = 2}, pose), _buildBLAS);
            break;
        case 2:
            created = assets.SpawnVisualRaw(COM::InChain(COM::SphereMeshDesc {.radius = .5f}, pose), _buildBLAS);
            break;
        case 3:
            created = assets.SpawnVisualRaw(COM::InChain(COM::CylinderMeshDesc {.radius = .5f, .height = 1}, pose), _buildBLAS);
            break;
        case 4:
            created = assets.SpawnVisualRaw(COM::InChain(COM::ConeMeshDesc {.radius = .5f, .height = 1}, pose), _buildBLAS);
            break;
    }
    if (!created.IsValid())
        return std::unexpected(SessionError::InvalidArgument);
    const Scene::ShapeKind shapes[] {
        Scene::ShapeKind::Box, Scene::ShapeKind::Plane, Scene::ShapeKind::Sphere, Scene::ShapeKind::Cylinder, Scene::ShapeKind::Cone
    };
    if (!engine.Entities()->Attach(
            created, Components::SceneSourceComponent {.shape = shapes[kind], .halfExtents = {.5f, .5f, .5f}, .extent = kind == 1 ? 2.f : .5f}
        )) {
        engine.Entities()->Despawn(created);
        return std::unexpected(SessionError::InvalidArgument);
    }
    if (auto ready = RefreshPrimitives(engine); !ready) {
        engine.Entities()->Despawn(created);
        return std::unexpected(ready.error());
    }
    state.selectedEntity = created;
    return created;
}
auto Session::Save(COM::IEngine& engine, const std::filesystem::path& path) -> std::expected<void, SessionError> {
    if (!_started || _engine.Get() != &engine)
        return std::unexpected(SessionError::NotStarted);
    if (auto ready = RefreshPrimitives(engine); !ready)
        return ready;
    auto scene         = Scene::Extract(engine);
    scene.name         = path.stem().string();
    auto          text = ReflectTOML::Serialize(scene);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out)
        return std::unexpected(SessionError::WriteFailed);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    out.close();
    if (out.fail())
        return std::unexpected(SessionError::WriteFailed);
    return {};
}
auto Session::Pick(COM::IEngine& engine, const Camera& camera, const ViewportRect& viewport, float mouseX, float mouseY) -> Entity {
    if (!viewport.width || !viewport.height || !std::isfinite(mouseX) || !std::isfinite(mouseY) || mouseX < float(viewport.x) || mouseY < float(viewport.y) ||
        double(mouseX) >= double(viewport.x) + viewport.width || double(mouseY) >= double(viewport.y) + viewport.height)
        return Entity {};
    float x       = 2 * (mouseX - float(viewport.x)) / float(viewport.width) - 1;
    float y       = 2 * (mouseY - float(viewport.y)) / float(viewport.height) - 1;
    auto  inverse = (camera.GetProjectionMatrix(float(viewport.width) / float(viewport.height)) * camera.GetViewMatrix()).Inversed();
    auto  near = inverse * FVec4 {x, y, 0, 1}, far = inverse * FVec4 {x, y, 1, 1};
    if (std::abs(near.w) < 1e-8f || std::abs(far.w) < 1e-8f)
        return Entity {};
    FVec3 origin {near.x / near.w, near.y / near.w, near.z / near.w};
    FVec3 end {far.x / far.w, far.y / far.w, far.z / far.w};
    auto  hit = engine.Simulation()->Raycast(origin.Cast<double>(), (end - origin).Normalized(), 1000, Physics::BodyID {});
    if (hit.hasHit) {
        auto& entities = *engine.Entities();
        auto  findRole = [&]<typename CompT>() -> Entity {
            for (auto entity: entities.EntitiesWith<CompT>()) {
                auto* body = entities.Get<CompT>(entity);
                if (body && body->bodyID == hit.bodyID && !entities.Get<Components::PendingDestroy>(entity))
                    return entity;
            }
            return Entity {};
        };
        if (const Entity e = findRole.template operator()<Components::StaticBodyComponent>(); e != Entity {})
            return e;
        if (const Entity e = findRole.template operator()<Components::KinematicBodyComponent>(); e != Entity {})
            return e;
        if (const Entity e = findRole.template operator()<Components::DynamicBodyComponent>(); e != Entity {})
            return e;
        if (const Entity e = findRole.template operator()<Components::CharacterBodyComponent>(); e != Entity {})
            return e;
    }
    return Entity {};
}
auto Session::Frame(COM::IEngine& engine, HostUI& hostUI, float dt) -> std::expected<void, SessionError> {
    if (!_started || _engine.Get() != &engine)
        return std::unexpected(SessionError::NotStarted);
    if (!std::isfinite(dt) || dt < 0)
        return std::unexpected(SessionError::InvalidArgument);
    if (auto ready = RefreshPrimitives(engine); !ready)
        return ready;
    hostUI.BeginFrame();
    const COM::HostInputInfo input = engine.ReadHostInput(engine.PrimaryWindow(), false);
    auto& entities     = *engine.Entities();
    auto& gui          = hostUI.Context();
    auto  cameraEntity = entities.SingletonEntity<Components::MainCameraTagComponent>();
    auto* cc           = cameraEntity.HasValue() ? entities.Get<Components::CameraComponent>(cameraEntity.Value()) : nullptr;
    if (!cc)
        return std::unexpected(SessionError::MissingCamera);
    Camera     camera = cc->camera;
    const auto extent = engine.WindowExtent(engine.PrimaryWindow());
    float      left = std::min(kLeftPanelWidth, float(extent.width)), right = std::max(left, float(extent.width) - kRightPanelWidth);
    if (auto box = gui.GetLastFrameRect("HierarchyPanel"))
        left = std::clamp(box->x + box->width, 0.f, float(extent.width));
    if (auto box = gui.GetLastFrameRect("InspectorPanel"))
        right = std::clamp(box->x, left, float(extent.width));
    ViewportRect viewport {.x = uint32_t(left), .y = 0, .width = uint32_t(right - left), .height = extent.height};
    engine.Graphics()->SetViewport(viewport);
    bool keyboard        = gui.IsTextInputFocused();
    bool transformActive = state.transformMode != State::TransformMode::None;
    UpdateTransformMode(entities, input, state, camera, SceneViewport {viewport.x, viewport.y, viewport.width, viewport.height}, keyboard);
    bool escape = input.IsKeyDown(KeyCode::Escape);
    if (escape && !_escapeDown && !keyboard && !transformActive)
        state.selectedEntity = Entity {};
    _escapeDown = escape;
    bool save   = (input.IsKeyDown(KeyCode::LControl) || input.IsKeyDown(KeyCode::RControl)) && input.IsKeyDown(KeyCode::S);
    if (save && !_saveDown && !keyboard)
        if (auto saved = Save(engine, "scene.toml"); !saved)
            return saved;
    _saveDown  = save;
    bool mouse = input.IsMouseButtonDown(MouseButton::Left);
    if (mouse && !_mouseDown && !keyboard && !transformActive && !input.IsMouseButtonDown(MouseButton::Right) && input.mouseX >= left && input.mouseX < right)
        state.selectedEntity = Pick(engine, camera, viewport, input.mouseX, input.mouseY);
    _mouseDown = mouse;
    if (auto drawn = Draw(engine, hostUI, dt); !drawn)
        return drawn;
    if (state.requestedSpawn >= 0) {
        int kind             = state.requestedSpawn;
        state.requestedSpawn = -1;
        float yaw = camera.yaw.ToRadians().value, pitch = camera.pitch.ToRadians().value;
        auto  forward = FVec3 {std::cos(yaw) * std::cos(pitch), std::sin(pitch), std::sin(yaw) * std::cos(pitch)}.Normalized();
        if (auto spawned = SpawnShape(engine, kind, camera.position + forward * 8); !spawned)
            return std::unexpected(spawned.error());
    }
    // UI submits capture first; Advance evaluates actions and runs only the
    // requested simulation time. The host poses its camera before Finish.
    auto pipeline = COM::Ref<COM::IFramePipeline>::Adopt(engine.Query<COM::IFramePipeline>());
    if (!pipeline)
        return std::unexpected(RefuseMissing("The engine exposes no COM::IFramePipeline; the session cannot stage a frame."));
    auto advanced = pipeline->AdvanceFrame(simulationRunning ? dt : 0);
    if (!advanced.HasValue())
        return std::unexpected(Refuse(advanced.Error()));
    if (!keyboard && state.transformMode == State::TransformMode::None)
        if (auto* component = entities.Get<Components::CameraComponent>(cameraEntity.Value()))
            FreeCam::Drive(component->camera, FreeCam::Component {.speed = 25}, FreeCam::ReadInput(*engine.Actions()), dt);
    auto finished = pipeline->FinishFrame();
    if (!finished.HasValue()) {
        pipeline->CancelFrame();
        return std::unexpected(Refuse(finished.Error()));
    }
    return {};
}
void Session::Stop(COM::IEngine& engine) {
    if (_engine.Get() != &engine)
        return;
    if (auto pipeline = COM::Ref<COM::IFramePipeline>::Adopt(engine.Query<COM::IFramePipeline>()); pipeline && pipeline->FramePending())
        pipeline->CancelFrame();
    engine.Graphics()->SetViewport(_previousViewport);
    ReleaseFallbackMeshes(engine);
    _started = false;
    _materials.clear();
    _engine   = {};
    state     = State {};
    _saveDown = _escapeDown = _mouseDown = false;
}
} // namespace ZHLN::Editor
