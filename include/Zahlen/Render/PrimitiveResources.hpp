// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Stateless bridge from a procedural recipe to caller-owned render resources.
// Entity composition and resource lifetime remain with the caller: cached
// acquisitions must be bound to AssetResourceBindingComponent, while uncached
// uploads/materials are tracked by the caller's ResourceScope.

#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/COM/ISceneResourceCache.hpp>
#include <Zahlen/Render/GeometryPrimitives.hpp>
#include <Zahlen/Render/MeshUpload.hpp>
#include <Zahlen/Render/ResourceScope.hpp>

namespace ZHLN::PrimitiveResources {

struct Acquired {
    MeshBuffers buffers {};
    MaterialID material {};
    float boundsRadius = 0.0f;
    AssetID meshKey {};
    bool cacheOwned = false;
};

[[nodiscard]] inline auto BuildGeometry(const PrimitiveRecipe& recipe) -> GeometryPrimitives::MeshData {
    switch (recipe.kind) {
        case PrimitiveKind::Box: return GeometryPrimitives::MakeBox(recipe.halfExtents, recipe.color);
        case PrimitiveKind::Plane: return GeometryPrimitives::MakePlane(recipe.radius, recipe.color);
        case PrimitiveKind::Sphere: return GeometryPrimitives::MakeSphere(recipe.radius, recipe.color);
        case PrimitiveKind::Cylinder: return GeometryPrimitives::MakeCylinder(recipe.radius, recipe.height, recipe.color);
        case PrimitiveKind::Cone: return GeometryPrimitives::MakeCone(recipe.radius, recipe.height, recipe.color);
        case PrimitiveKind::Tetrahedron: return GeometryPrimitives::MakeTetrahedron(recipe.color);
    }
    return {};
}

// Uses ISceneResourceCache when supplied. Otherwise uploads fresh GPU resources
// and records their ownership in `fallback`; callers must keep that scope alive
// for as long as entities refer to the returned buffers/material.
[[nodiscard]] inline auto Acquire(
    IGraphicsDevice& graphics, ISceneResourceCache* cache, ResourceScope& fallback,
    const PrimitiveRecipe& recipe, const MaterialConfig& material, bool buildBLAS = false
) -> COM::Result<Acquired> {
    if (cache != nullptr) {
        PrimitiveRecipe effectiveRecipe = recipe;
        effectiveRecipe.buildBLAS = effectiveRecipe.buildBLAS || buildBLAS;
        const auto mesh = cache->AcquirePrimitive(effectiveRecipe);
        if (!mesh.HasValue()) return mesh.Error();
        const auto mat = cache->AcquireMaterial(material);
        if (!mat.HasValue()) {
            cache->ReleaseMesh(mesh.Value().key);
            return mat.Error();
        }
        return Acquired {
            .buffers = mesh.Value().buffers,
            .material = mat.Value(),
            .boundsRadius = mesh.Value().boundsRadius,
            .meshKey = mesh.Value().key,
            .cacheOwned = true,
        };
    }

    auto geometry = BuildGeometry(recipe);
    if (geometry.Empty()) return COM::Error::InvalidArgument;
    const auto buffers = MeshUpload::Upload(
        graphics,
        MeshUpload::Streams::From(geometry.positions, geometry.indices, geometry.tangentFrames, geometry.surfaces),
        {.buildBLAS = buildBLAS}
    );
    if (!buffers.HasValue()) return buffers.Error();
    const auto createdMaterial = graphics.CreateMaterial(material);
    if (!createdMaterial.HasValue()) {
        MeshUpload::Destroy(graphics, buffers.Value());
        return createdMaterial.Error();
    }
    fallback.Track(buffers.Value());
    fallback.Track(createdMaterial.Value());
    return Acquired {
        .buffers = buffers.Value(),
        .material = createdMaterial.Value(),
        .boundsRadius = geometry.BoundsRadius(),
    };
}

} // namespace ZHLN::PrimitiveResources
