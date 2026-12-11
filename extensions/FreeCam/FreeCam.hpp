// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <Zahlen/Input/ActionValues.hpp>
#include <Zahlen/ECS/Systems.hpp>
#include <Zahlen/Render/RenderComponents.hpp>
#include <Zahlen/Math/Camera.hpp>
#include <Zahlen/Math/Vec3.hpp>
namespace ZHLN {
struct IEngine;
struct IEntities;
struct IActionContext;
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
void UpdateSystem(Query<const TagComponent&, const Component&, RenderComponents::CameraComponent&> cameras, ActionReader actions, FrameDt dt);
void Seed(IEntities& entities);
void Drive(Camera& camera, const Component& knobs, const InputSnapshot& input, float dt);
// Apply only drives already attached cameras; Step also seeds the boot camera.
void Apply(IEntities&, const InputSnapshot&, float dt);
void Step(IEngine&, float dt);
bool Attach(IEntities&, const Component& config);
bool Attach(IEntities&, float speed = 12.0f, bool lookRequiresButton = true);
void Detach(IEntities&);
// Explicit Application::AddLayer composition. No automatic installation.
struct Layer {
    void BeforeRender(IEngine& engine, float dt) {
        Step(engine, dt);
    }
};
} // namespace ZHLN::FreeCam
