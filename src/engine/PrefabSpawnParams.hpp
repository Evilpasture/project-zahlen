// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Internal resolved spawn configuration assembled inside src/engine/com/Engine.cpp
// from orthogonal COM::InChain spawn slices (Physics::Pose, Physics::DynamicMotion,
// DrawFlags, PrefabSpawnFlags, MaterialID, MaterialConfig, and role-legal Physics
// modifiers). Never crosses the COM boundary. Appearance is material-first: no
// material slice resolves to the neutral material the caller registers.

#include <Zahlen/Asset/AssetID.hpp>
#include <Zahlen/Render/RenderIDs.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include <Zahlen/Math/Quat.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/Math/Vec4.hpp>
#include <Zahlen/Render/Types.hpp>
#include <physics/Physics.hpp>
#include <render/Material.hpp>
#include <cstdint>

namespace ZHLN::PrefabFactory {

struct SpawnParams {
    ZHLN::DVec3 position {};
    ZHLN::Quat  rotation = ZHLN::Quat::Identity();
    ZHLN::FVec3 scale    {1.0f, 1.0f, 1.0f};
    ZHLN::FVec3 velocity {};

    bool createPhysics         = false;
    bool useBoxColliders       = false;
    bool isStaticPhysics       = true;
    bool isKinematicPhysics    = false;
    bool startAsleep           = false;
    bool isAnimated            = false;
    bool emissiveVirtualLights = false;

    Physics::BodyModifiers bodyModifiers {};

    DrawFlags drawFlags = DrawFlags::None;

    // The material, and nothing else: a MaterialID or MaterialConfig slice
    // resolves here; without one the spawn is unlit white and named by hash.
    MaterialID         materialOverrideAsset {};
    Renderer::Material materialOverride      = {.pipeline = PipelineID {}};
};

} // namespace ZHLN::PrefabFactory
