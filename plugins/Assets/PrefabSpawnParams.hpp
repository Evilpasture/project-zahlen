// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "ModelPrefab.hpp"
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Math/Quat.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/Render/RenderIDs.hpp>
#include <Zahlen/Render/Types.hpp>
#include <array>
#include <cstddef>
#include <cstdint>

namespace ZHLN::Assets {

enum class SpawnBodyRole : uint8_t {
    Visual,
    Static,
    Dynamic,
    Kinematic,
};

// Fixed-capacity header list of validated physics modifier ChainInNodes whose
// payload pointers reference the caller's synchronous Instantiate*Raw chain.
// Forwarded straight to ISimulation without unpacking and re-packing fields.
// `pNext` links are wired only when attached inside AttachPhysicsBody so
// SpawnParams remains safely movable/returnable by value.
struct PhysicsModifierChain {
    static constexpr size_t kMaxNodes = 6;

    std::array<COM::ChainInNode, kMaxNodes> nodes {};
    uint8_t                                 count    = 0;
    bool                                    isSensor = false;

    template <COM::ChainPayload T>
    auto Push(const T& callerPayload) noexcept -> bool {
        if (count >= kMaxNodes) return false;
        nodes[count++] = COM::MakeInNode(callerPayload, nullptr);
        return true;
    }
};

struct SpawnParams {
    SpawnBodyRole bodyRole = SpawnBodyRole::Visual;

    DVec3 position {};
    Quat  rotation = Quat::Identity();
    FVec3 scale {1.0f, 1.0f, 1.0f};

    bool useBoxColliders       = false;
    bool isAnimated            = false;
    bool emissiveVirtualLights = false;

    DrawFlags            drawFlags = DrawFlags::None;
    MaterialID           materialOverrideAsset {};
    CachedMaterialTraits materialOverrideTraits {};

    PhysicsModifierChain physicsModifiers {};

    [[nodiscard]] constexpr auto HasPhysics() const noexcept -> bool {
        return bodyRole != SpawnBodyRole::Visual;
    }
};

} // namespace ZHLN::Assets
