// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <Zahlen/ECS/Entity.hpp>
#include <span>

namespace ZHLN {

class World;
namespace ECS {
class Registry;
}

struct SceneCleanupHooks {
    void* userData                                                                       = nullptr;
    void (*preCleanup)(void* userData, std::span<const Entity> pendingDestroy, bool all) = nullptr;
    void (*postPhysics)(void* userData, ECS::Registry& registry, bool all)               = nullptr;
};

struct SceneCleanupSystem {
    static void ProcessPending(World& world, ECS::Registry& registry, const SceneCleanupHooks& hooks = {});
    static void ClearAll(World& world, ECS::Registry& registry, const SceneCleanupHooks& hooks = {});
};

}
