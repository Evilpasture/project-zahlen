// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Zahlen/ECS/ScopedSystem.hpp>
#include <Zahlen/ECS/Systems.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/ECS/Entity.hpp>
#include <Zahlen/Input/ActionValues.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <string_view>

namespace ZHLN {
struct IEngine;
struct IEntities;
} // namespace ZHLN

namespace ZHLN::CameraRig {
struct Input {
    static constexpr std::string_view kActionMap = "camera";
    static constexpr ActionMapConfig  kDefaultMap {.name = kActionMap, .consumePhysicalInputs = false};

    Axis2DValue look ZHLN_ANNOTATION(BindDelta<InputBinding::MouseDelta2D()> {}) {};
    bool        lookActive ZHLN_ANNOTATION(Bind<InputBinding::Mouse(MouseButton::Right)> {}) = false;
    float       zoom ZHLN_ANNOTATION(BindDelta<InputBinding::MouseWheel()> {})               = 0.0f;
};
struct TargetComponent {
    Entity    target {};
    float     distance       = 4.5f;
    float     targetDistance = 4.5f;
    DegF      yaw            {-90.0f};
    DegF      pitch          {-10.0f};
    FVec3     targetOffset   = {0.0f, 1.3f, 0.0f};
    float     stiffness      = 15.0f;

    // The renderer's vignette reads PostProcessSettingsComponent; these two
    // fields exist for authored/scripted rig state and stay part of the
    // component's FFI-visible layout.
    float vignetteIntensity = 1.10f;
    float vignettePower     = 1.50f;
    DegF  fov               {45.0f};
    DegF  targetFov         {45.0f};

    FVec3    smoothTargetPos     = FVec3::Zero();
    uint32_t hasInitSmoothTarget = 0;
};

// Ensure a main camera has an orbit target during layer setup.
void Seed(IEntities& entities);

struct Layer {
    auto Start(IEngine& engine) -> COM::Result<void>;
    void BeforeRender(IEngine& engine, float dt);
    void Stop(IEngine&) noexcept;

  private:
    ScopedSystem _updateSystem {};
    Entity       _seededMainCamera {};
};
} // namespace ZHLN::CameraRig
