// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Zahlen/Asset/AssetID.hpp>
#include <Zahlen/Core/Optional.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/ECS/Entity.hpp>
#include <engine/ModelPrefab.hpp>
#include <engine/PrefabSpawnParams.hpp>
#include <core/Error.hpp>
#include <expected>
#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/Math/Vec4.hpp>
#include <physics/Physics.hpp>
#include <Zahlen/Render/Types.hpp>
#include <string_view>

namespace ZHLN {
class Engine;
namespace Renderer {
class RenderContext;
} // namespace Renderer
class AssetManager;
class ArticulationContext;
} // namespace ZHLN

namespace ZHLN::PrefabFactory {

// This factory instantiates prefabs. It builds no primitives: a scene that wants
// a box generates the box's streams and composes the entity itself, and the
// entity cleanup a spawner used to attach is the caller's SceneResources call.

auto LoadModelPrefab(Engine& engine, std::string_view path) -> ZHLN::Optional<ModelPrefab&>;

auto InstantiatePrefab(Engine& engine, const ModelPrefab& prefab, const SpawnParams& params, Entity* outBuffer = nullptr, uint32_t maxCount = 0) -> uint32_t;
auto InstantiatePrefab(Engine& engine, std::string_view path, const SpawnParams& params, Entity* outBuffer = nullptr, uint32_t maxCount = 0) -> uint32_t;

} // namespace ZHLN::PrefabFactory
