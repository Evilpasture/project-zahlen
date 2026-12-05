// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <Zahlen/Asset/AssetID.hpp>
#include <core/ErrorCode.hpp>
#include <Zahlen/Core/Optional.hpp>
#include <Zahlen/ECS/Entity.hpp>
#include <engine/PrefabSpawnParams.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/Math/Vec4.hpp>
#include <Zahlen/Render/Types.hpp>
#include <render/Mesh.hpp>
#include <cstdint>
#include <expected>
#include <optional>
#include <string_view>

namespace ZHLN {
class Engine;
class AssetManager;
class PhysicsContext;
namespace Renderer {
class RenderContext;
} // namespace Renderer
struct ModelPrefab;

namespace ECS {
class Registry;
}
namespace PrefabFactory {

auto InstantiatePrefabInternal(
    Renderer::RenderContext&       gfx,
    ECS::Registry&       reg,
    PhysicsContext&      pc,
    const ModelPrefab&   prefab,
    const SpawnParams&   params,
    Entity*              outBuffer,
    uint32_t             maxCount,
    void (*onRoot)(void*, Entity),
    void* rootUserdata
) -> uint32_t;
} // namespace PrefabFactory
} // namespace ZHLN
