// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Internal resolved spawn configuration assembled inside src/engine/com/Engine.cpp
// from orthogonal COM::InChain spawn slices (Physics::Pose, Physics::DynamicMotion,
// ColorOverride, RoughnessOverride, MetallicOverride, DrawFlags, PrefabSpawnFlags,
// MaterialID, MaterialConfig, and role-legal Physics modifiers). Never crosses
// the COM boundary. The has*Override flags are resolved outcomes of slice
// presence in the chain, not author-facing state.

#include <Zahlen/Core/AssetID.hpp>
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

    bool createPhysics          = false;
    bool useBoxColliders        = false;
    bool isStaticPhysics        = true;
    bool isKinematicPhysics     = false;
    bool startAsleep            = false;
    bool isAnimated             = false;
    bool emissiveVirtualLights  = false;
    bool hasColorOverride       = false;
    bool hasRoughnessOverride   = false;
    bool hasMetallicOverride    = false;

    Physics::BodyModifiers bodyModifiers {};

    DrawFlags drawFlags = DrawFlags::None;

    float       roughness = 0.5f;
    float       metallic  = 0.0f;
    ZHLN::FVec4 color     {0.8f, 0.4f, 0.2f, -1.0f};

    MaterialID materialOverrideAsset {};
    Material   materialOverride      = {.pipeline = PipelineID {}};
};

} // namespace ZHLN::PrefabFactory
