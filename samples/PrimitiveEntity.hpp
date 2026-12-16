// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/ISceneResourceCache.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/Render/PrimitiveResources.hpp>
#include <Zahlen/Render/RenderComponents.hpp>

namespace ZHLN::Samples {

// Entity composition only: resource acquisition goes through the scene
// resource cache, which the host composition guarantees is registered.
inline auto ComposePrimitive(
    IEngine& engine, ISceneResourceCache* cache,
    const PrimitiveRecipe& recipe, const Physics::Pose& pose,
    const MaterialConfig& material, DrawFlags flags = DrawFlags::None
) -> Entity {
    return cache != nullptr
               ? PrimitiveResources::Spawn(engine, *cache, recipe, pose, material, flags, recipe.buildBLAS)
               : Entity {};
}

} // namespace ZHLN::Samples
