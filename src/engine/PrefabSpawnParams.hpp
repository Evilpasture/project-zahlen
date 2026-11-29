// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Internal resolved spawn configuration assembled inside src/engine/com/Engine.cpp
// from orthogonal COM::InChain spawn slices (SpawnPose, SpawnPhysicsDesc,
// SpawnVisualOverride, SpawnAnimationDesc, SpawnLightingDesc, MaterialID,
// MaterialConfig, Physics::Sensor, Physics::CollisionFilter). Never crosses
// the COM boundary.

#include <Zahlen/Core/AssetID.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include <Zahlen/Math/Quat.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/Math/Vec4.hpp>
#include <Zahlen/Render/Types.hpp>
#include <render/Material.hpp>
#include <cstdint>

namespace ZHLN::PrefabFactory {

struct SpawnParams {
    ZHLN::DVec3 position {};
    ZHLN::Quat  rotation = ZHLN::Quat::Identity();
    ZHLN::FVec3 scale    {1.0f, 1.0f, 1.0f};

    bool     createPhysics            = false;
    bool     useBoxColliders          = false;
    bool     isStaticPhysics          = true;
    bool     isKinematicPhysics       = false;
    bool     isSensor                 = false;
    bool     sensorDetectStaticBodies = false;
    bool     startAsleep              = false;
    bool     isAnimated               = false;
    bool     hasVisualOverride        = false;
    uint32_t physicsCategory          = 0xFFFFFFFFU;
    uint32_t physicsMask              = 0xFFFFFFFFU;

    bool emissiveVirtualLights = false;

    DrawFlags drawFlags = DrawFlags::None;

    float       roughness = 0.5f;
    float       metallic  = 0.0f;
    ZHLN::FVec4 color     {0.8f, 0.4f, 0.2f, -1.0f};

    MaterialID materialOverrideAsset = InvalidMaterialID;
    Material   materialOverride      = {.pipeline = PipelineID::Invalid};
};

} // namespace ZHLN::PrefabFactory
