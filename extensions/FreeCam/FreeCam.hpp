// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <Zahlen/Input/ActionValues.hpp>
#include <Zahlen/ECS/Systems.hpp>
#include <Zahlen/Render/RenderComponents.hpp>
#include <Zahlen/Math/Camera.hpp>
#include <Zahlen/Math/Vec3.hpp>
namespace ZHLN {
struct IEntities;
struct IActionReader;
} // namespace ZHLN
namespace ZHLN::FreeCam {
struct TagComponent {};

struct Component {
    float speed            = 12.0f;
    float lookSensitivity  = 0.12f;
    float sprintMultiplier = 3.0f;
    bool  enabled          = true;
    // When true (the default) look motion is read only while RMB is held, which
    // is what a desktop host with a visible cursor wants. A host that captures
    // the mouse -- Window::CaptureMouse(true), GLFW_CURSOR_DISABLED -- has no
    // cursor to drag with, and the deltas arrive whether or not a button is
    // down, so it sets this false and looks freely.
    bool  lookRequiresButton = true;
};

// Host-owned snapshot. Capturing input and stepping can be scheduled separately;
// no device injection, Engine module, graph, or Registry is involved.
struct InputSnapshot {
    FVec3       movement {}; // right, up, forward; normalized by Drive
    Axis2DValue look {};
    bool        lookButton = false;
    bool        sprint     = false;
};
auto ReadInput(const IActionReader& input) -> InputSnapshot;

// Signature-driven Render-graph system. A host seeds the boot camera with
// Seed()/Attach() and registers this once through
// AddSystem<&FreeCam::UpdateSystem>(scheduler, System::Stage::Render,
// System::Placement::Before, "CameraSystem"). There is no per-frame
// IEngine/IEntities step path: the query and ActionReader are resolved from the
// system signature by ISystemScheduler.
void UpdateSystem(
    Query<const TagComponent&, const Component&, RenderComponents::CameraComponent&> cameras,
    ActionReader actions, FrameDt dt
);

void Seed(IEntities& entities);
void Drive(RenderComponents::CameraComponent& camera, const Component& knobs, const InputSnapshot& input, float dt);
bool Attach(IEntities&, const Component& config);
bool Attach(IEntities&, float speed = 12.0f, bool lookRequiresButton = true);
void Detach(IEntities&);
} // namespace ZHLN::FreeCam
