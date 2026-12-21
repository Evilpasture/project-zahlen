// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Zahlen/Math/Vec3.hpp>
// The other half of "import down to native representation, let the
// instantiator do the rest": this turns the entity lump into a plain
// ZHLN::Scene::Document description -- the same document the reflection TOML
// layer parses -- and ZHLN::Scene::Instantiate does all the spawning. World
// geometry arrives as a single Entity::source pointing at the .bsp
// virtual path, which the prefab cache resolves once the importer adapter has
// filled it.

#include "Geometry.hpp"
#include "Read.hpp"
#include <Scene/Scene.hpp>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ZHLN::BSP {

// Lighting summary collected while describing a BSP entity lump, returned as
// data so this module remains a pure, logger-free builder.
struct SceneLightingStats {
    size_t punctualLights      = 0;
    size_t shadowCastingLights = 0;
    size_t shadowFacesUsed     = 0;
    size_t shadowFaceBudget    = 0;
    size_t suppressedLights    = 0;
};

// Entity classes mapped onto the scene model: world geometry, lights, player
// camera start, static/dynamic props, as well as interactive entities
// (func_door, func_button, trigger_*, prop_door_rotating) with their kinematic
// bodies, bounding extents, and prefab sources retained for ECS initialization.
[[nodiscard]] auto DescribeScene(
    const Map&           map,
    std::string_view     virtualPath,
    const ImportOptions& options = {},
    SceneLightingStats*  stats   = nullptr
) -> Scene::Document;

// Converts a Source forward direction (and roll) into the engine's Euler
// triplet: pitch about +X, yaw about +Y, roll about +Z, with +X as the model
// forward axis. Exposed so the heading conversion is testable against Jolt's
// own quaternion builder rather than a second copy of the formula.
[[nodiscard]] auto EngineEulerAnglesFromSourceAngles(FVec3 sourceAnglesDegrees, const ImportOptions& options) -> FVec3;

} // namespace ZHLN::BSP
