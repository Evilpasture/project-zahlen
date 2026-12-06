// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// SceneSpawn/SceneSpawn.hpp
//
// Header-only scene-primitive composition over public COM seams. Every upload
// and inline material has an explicit owner so fire-and-forget GPU leaks are
// impossible by construction:
//
//   1. Cached path (`const COM::PrimitiveRecipe&` with `ctx.cache` present):
//      acquires deduplicated meshes and inline materials from
//      COM::ISceneResourceCache and attaches COM::AssetResourceBindingComponent
//      so IEntityLifecycle releases them on Despawn()/ClearScene() and the
//      cache re-uploads/patches them automatically across RecreateGraphicsDevice().
//   2. Scoped path (`ZHLN::ResourceScope&` + `PrimitiveRecipe` or `MeshData`):
//      for core-only hosts running without zahlen_plugin_assets, or for callers
//      with custom procedural GeometryPrimitives::MeshData. With a
//      PrimitiveRecipe, prefers `ctx.cache` when registered and falls back to
//      uploading/tracking in `scope` when absent. Raw `MeshData` always tracks
//      its GPU allocation explicitly in `scope`.
//   3. Borrowed-buffer path (`const MeshBuffers&` + `MaterialID`):
//      composes an entity referencing GPU resources the caller already owns.
//
// Pure header-only upload + composition; holds no global state and pulls no
// codec or meshlet-cooking dependencies into zahlen_toolkit.

#include <Geometry/GeometryPrimitives.hpp>
#include <Graphics/MeshUpload.hpp>
#include <Graphics/ResourceScope.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/COM/ISceneResourceCache.hpp>
#include <Zahlen/COM/IServiceRegistry.hpp>
#include <Zahlen/COM/ISimulation.hpp>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Core/COM/Ref.hpp>
#include <Zahlen/Core/Hash.hpp>
#include <Zahlen/Core/String.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include <Zahlen/Physics/PhysicsShapes.hpp>
#include <Zahlen/Physics/PhysicsValues.hpp>
#include <Zahlen/Render/RenderIDs.hpp>
#include <Zahlen/Render/Types.hpp>

#include <bit>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

namespace ZHLN::SceneSpawn {

// The seams a primitive spawn needs. Null `simulation` is allowed when spawning
// pure visuals; `cache` is populated automatically by `CtxOf(engine)` whenever
// zahlen_plugin_assets (or Assets::EnsureSceneResourceCache) is active.
struct Ctx {
    COM::IEntities*                    entities   = nullptr;
    COM::IGraphicsDevice*              graphics   = nullptr;
    COM::ISimulation*                  simulation = nullptr;
    COM::Ref<COM::ISceneResourceCache> cache {};
};

[[nodiscard]] inline auto CtxOf(COM::IEngine& engine) noexcept -> Ctx {
    COM::Ref<COM::ISceneResourceCache> cache {};
    if (COM::IServiceRegistry* services = engine.Services(); services != nullptr) {
        cache = services->Query<COM::ISceneResourceCache>();
    }
    return Ctx {
        .entities   = engine.Entities(),
        .graphics   = engine.Graphics(),
        .simulation = engine.Simulation(),
        .cache      = std::move(cache),
    };
}

[[nodiscard]] inline auto CtxOf(COM::IEngine& engine, COM::ISceneResourceCache& cache) noexcept -> Ctx {
    return Ctx {
        .entities   = engine.Entities(),
        .graphics   = engine.Graphics(),
        .simulation = engine.Simulation(),
        .cache      = COM::Ref<COM::ISceneResourceCache>(&cache),
    };
}

[[nodiscard]] inline bool Usable(const Ctx& ctx) noexcept {
    return ctx.entities != nullptr && ctx.graphics != nullptr;
}

// Normalizes -0.0f to +0.0f so equivalent values share one content key.
[[nodiscard]] inline auto ScalarBits(float value) noexcept -> std::size_t {
    return static_cast<std::size_t>(std::bit_cast<uint32_t>(value == 0.0f ? 0.0f : value));
}

[[nodiscard]] inline auto LocalPosition(const Physics::Pose& pose) noexcept -> FVec3 {
    return FVec3 {
        static_cast<float>(pose.position.x),
        static_cast<float>(pose.position.y),
        static_cast<float>(pose.position.z),
    };
}

[[nodiscard]] inline auto MaxScale(const Physics::Pose& pose) noexcept -> float {
    const float sx  = pose.scale.x < 0.0f ? -pose.scale.x : pose.scale.x;
    const float sy  = pose.scale.y < 0.0f ? -pose.scale.y : pose.scale.y;
    const float sz  = pose.scale.z < 0.0f ? -pose.scale.z : pose.scale.z;
    const float max = sx > sy ? sx : sy;
    return sz > max ? sz : max;
}

[[nodiscard]] inline auto KeyOfMaterial(const COM::MaterialConfig& material) -> MaterialID {
    std::size_t seed = static_cast<std::size_t>(Hash64("ZHLN::SceneMaterial::v1"));
    HashCombine(seed, ScalarBits(material.baseColor.x));
    HashCombine(seed, ScalarBits(material.baseColor.y));
    HashCombine(seed, ScalarBits(material.baseColor.z));
    HashCombine(seed, ScalarBits(material.baseColor.w));
    HashCombine(seed, ScalarBits(material.emissive.x));
    HashCombine(seed, ScalarBits(material.emissive.y));
    HashCombine(seed, ScalarBits(material.emissive.z));
    HashCombine(seed, ScalarBits(material.roughness));
    HashCombine(seed, ScalarBits(material.metallic));
    HashCombine(seed, static_cast<std::size_t>(material.alphaMode));
    HashCombine(seed, static_cast<std::size_t>(material.unlit ? 1U : 0U));
    HashCombine(seed, static_cast<std::size_t>(material.doubleSided ? 1U : 0U));
    const uint64_t raw = static_cast<uint64_t>(seed);
    return MaterialID {raw == 0 ? 1ULL : raw};
}

// Acquires a refcounted inline material from `cache`. Caller owns the returned
// ref (attach via AssetResourceBindingComponent::materialKey or call
// `cache.ReleaseMaterial(id)`).
[[nodiscard]] inline auto AcquireMaterial(COM::ISceneResourceCache& cache, const COM::MaterialConfig& material) noexcept -> MaterialID {
    const auto res = cache.AcquireMaterial(material);
    return res.HasValue() ? res.Value() : MaterialID {};
}

// Registers an inline material under its deterministic content key if not yet
// present, tracking newly created IDs inside `scope` so they are unregistered
// when `scope` releases on the matching device generation.
[[nodiscard]] inline auto EnsureMaterial(const Ctx& ctx, ResourceScope& scope, const COM::MaterialConfig& material) -> MaterialID {
    if (ctx.graphics == nullptr) {
        return MaterialID {};
    }
    const MaterialID key = KeyOfMaterial(material);
    if (ctx.graphics->GetMaterial(key).HasValue()) {
        return key;
    }
    if (!ctx.graphics->RegisterMaterial(key, COM::InChain(material)).HasValue()) {
        return MaterialID {};
    }
    if (!scope.MatchesDevice() && scope.Empty()) {
        scope.Reset(*ctx.graphics);
    }
    return scope.Track(key);
}

// Registers (or reuses) a neutral opaque fallback material tracked in `scope`.
[[nodiscard]] inline auto DefaultMaterial(const Ctx& ctx, ResourceScope& scope) -> MaterialID {
    return EnsureMaterial(ctx, scope, COM::MaterialConfig::Basic());
}

// Builds CPU vertices for a PrimitiveRecipe (used only on the scoped fallback
// path when ISceneResourceCache is not loaded).
[[nodiscard]] inline auto BuildGeometry(const COM::PrimitiveRecipe& recipe) -> GeometryPrimitives::MeshData {
    switch (recipe.kind) {
        case COM::PrimitiveKind::Box:
            return GeometryPrimitives::MakeBox(recipe.halfExtents, recipe.color);
        case COM::PrimitiveKind::Plane:
            return GeometryPrimitives::MakePlane(recipe.radius, recipe.color);
        case COM::PrimitiveKind::Sphere:
            return GeometryPrimitives::MakeSphere(recipe.radius, recipe.color);
        case COM::PrimitiveKind::Cylinder:
            return GeometryPrimitives::MakeCylinder(recipe.radius, recipe.height, recipe.color);
        case COM::PrimitiveKind::Cone:
            return GeometryPrimitives::MakeCone(recipe.radius, recipe.height, recipe.color);
        case COM::PrimitiveKind::Tetrahedron:
            return GeometryPrimitives::MakeTetrahedron(recipe.color);
    }
    return {};
}

// Uploads a generated MeshData and transfers ownership directly to `scope`.
[[nodiscard]] inline auto Upload(
    const Ctx& ctx, ResourceScope& scope, const GeometryPrimitives::MeshData& mesh, bool buildBLAS = false
) -> MeshBuffers {
    if (ctx.graphics == nullptr || mesh.Empty()) {
        return {};
    }
    const MeshBuffers buffers = MeshUpload::Upload(
        *ctx.graphics,
        MeshUpload::Streams::From(mesh.positions, mesh.indices, mesh.tangentFrames, mesh.surfaces),
        MeshUpload::Options {.buildBLAS = buildBLAS}
    );
    if (!buffers.Valid()) {
        return {};
    }
    if (!scope.MatchesDevice() && scope.Empty()) {
        scope.Reset(*ctx.graphics);
    }
    return scope.Track(buffers);
}

// What a scene wants to say about where and how a primitive sits. `cullRadius`
// below zero asks for the radius the geometry implies.
struct MeshOptions {
    Physics::Pose          pose {};
    Physics::DynamicMotion motion {};
    DrawFlags              flags      = DrawFlags::None;
    float                  cullRadius = -1.0f;
    // A ray-traceable primitive costs a BLAS build. Off unless the scene says
    // otherwise, because most scene geometry is never traced.
    bool buildBLAS = false;
};

[[nodiscard]] inline auto CullRadiusOf(float meshBoundsRadius, const MeshOptions& options) noexcept -> float {
    if (options.cullRadius >= 0.0f) {
        return options.cullRadius;
    }
    return meshBoundsRadius * MaxScale(options.pose);
}

[[nodiscard]] inline auto CullRadiusOf(const GeometryPrimitives::MeshData& mesh, const MeshOptions& options) noexcept -> float {
    return CullRadiusOf(mesh.BoundsRadius(), options);
}

[[nodiscard]] inline auto EffectiveRecipe(const COM::PrimitiveRecipe& recipe, const MeshOptions& options) noexcept -> COM::PrimitiveRecipe {
    COM::PrimitiveRecipe effective = recipe;
    effective.buildBLAS            = recipe.buildBLAS || options.buildBLAS;
    return effective;
}

// Which body a scene asks for, as a value instead of a template argument. Only
// shapes that can be either a static or a moving body take this path; a plane
// is static or nothing, and says so at its call site.
enum class BodyRole : uint8_t {
    None = 0,
    Static,
    Dynamic,
    Kinematic,
};

// --- Borrowed-buffer composition (caller owns `buffers` & `material`) --------

[[nodiscard]] inline auto Compose(
    const Ctx& ctx, const MeshBuffers& buffers, float cullRadius, const MeshOptions& options, MaterialID material
) -> Entity {
    if (!Usable(ctx) || !material.IsValid() || !buffers.Valid()) {
        return Entity {};
    }
    float roughness = 0.5f;
    float metallic  = 0.0f;
    if (const auto found = ctx.graphics->GetMaterial(material); found.HasValue()) {
        roughness = found.Value().roughness;
        metallic  = found.Value().metallic;
    }
    const FVec3  position = LocalPosition(options.pose);
    const Mat4x4 world    = ComposeTransform(position, options.pose.rotation, options.pose.scale);
    return ctx.entities->Spawn(
        Components::NameComponent {.name = String64("Primitive")},
        Components::TransformComponent {.position = position, .rotation = options.pose.rotation, .scale = options.pose.scale},
        Components::WorldTransformComponent {.world = world, .previous = world},
        Components::MeshComponent {
            .buffers       = buffers,
            .materialAsset = material,
            .cullRadius    = cullRadius,
            .flags         = options.flags,
        },
        Components::PBRComponent {.roughness = roughness, .metallic = metallic}
    );
}

[[nodiscard]] inline auto Visual(
    const Ctx& ctx, const MeshBuffers& buffers, float cullRadius, const MeshOptions& options, MaterialID material
) -> Entity {
    return Compose(ctx, buffers, cullRadius, options, material);
}

template <Physics::StaticShape Shape, typename... Modifiers>
[[nodiscard]] inline auto Static(
    const Ctx& ctx, const MeshBuffers& buffers, float cullRadius, const Shape& shape, const MeshOptions& options, MaterialID material,
    const Modifiers&... modifiers
) -> Entity {
    const Entity entity = Compose(ctx, buffers, cullRadius, options, material);
    if (!entity.IsValid()) {
        return entity;
    }
    if (ctx.simulation == nullptr) {
        ctx.entities->Despawn(entity);
        return Entity {};
    }
    const auto body = ctx.simulation->CreateStaticBody(shape, options.pose, modifiers...);
    if (!body.HasValue()) {
        ctx.entities->Despawn(entity);
        return Entity {};
    }
    if (ctx.entities->Attach(entity, Components::StaticBodyComponent {.bodyID = body.Value()}) == nullptr) {
        ctx.simulation->DestroyBody(body.Value());
        ctx.entities->Despawn(entity);
        return Entity {};
    }
    return entity;
}

template <Physics::DynamicShape Shape, typename... Modifiers>
[[nodiscard]] inline auto Dynamic(
    const Ctx& ctx, const MeshBuffers& buffers, float cullRadius, const Shape& shape, const MeshOptions& options, MaterialID material,
    const Modifiers&... modifiers
) -> Entity {
    const Entity entity = Compose(ctx, buffers, cullRadius, options, material);
    if (!entity.IsValid()) {
        return entity;
    }
    if (ctx.simulation == nullptr) {
        ctx.entities->Despawn(entity);
        return Entity {};
    }
    const auto body = ctx.simulation->CreateDynamicBody(shape, options.pose, options.motion, modifiers...);
    if (!body.HasValue()) {
        ctx.entities->Despawn(entity);
        return Entity {};
    }
    if (ctx.entities->Attach(entity, Components::DynamicBodyComponent {.bodyID = body.Value()}) == nullptr) {
        ctx.simulation->DestroyBody(body.Value());
        ctx.entities->Despawn(entity);
        return Entity {};
    }
    return entity;
}

template <Physics::DynamicShape Shape, typename... Modifiers>
[[nodiscard]] inline auto Kinematic(
    const Ctx& ctx, const MeshBuffers& buffers, float cullRadius, const Shape& shape, const MeshOptions& options, MaterialID material,
    const Modifiers&... modifiers
) -> Entity {
    const Entity entity = Compose(ctx, buffers, cullRadius, options, material);
    if (!entity.IsValid()) {
        return entity;
    }
    if (ctx.simulation == nullptr) {
        ctx.entities->Despawn(entity);
        return Entity {};
    }
    const auto body = ctx.simulation->CreateKinematicBody(shape, options.pose, modifiers...);
    if (!body.HasValue()) {
        ctx.entities->Despawn(entity);
        return Entity {};
    }
    if (ctx.entities->Attach(entity, Components::KinematicBodyComponent {.bodyID = body.Value()}) == nullptr) {
        ctx.simulation->DestroyBody(body.Value());
        ctx.entities->Despawn(entity);
        return Entity {};
    }
    return entity;
}

template <typename Shape, typename... Modifiers>
    requires Physics::StaticShape<Shape> && Physics::DynamicShape<Shape>
[[nodiscard]] inline auto Any(
    const Ctx& ctx, const MeshBuffers& buffers, float cullRadius, const Shape& shape, BodyRole role, const MeshOptions& options,
    MaterialID material, const Modifiers&... modifiers
) -> Entity {
    switch (role) {
        case BodyRole::None:
            return Compose(ctx, buffers, cullRadius, options, material);
        case BodyRole::Static:
            return Static(ctx, buffers, cullRadius, shape, options, material, modifiers...);
        case BodyRole::Dynamic:
            return Dynamic(ctx, buffers, cullRadius, shape, options, material, modifiers...);
        case BodyRole::Kinematic:
            return Kinematic(ctx, buffers, cullRadius, shape, options, material, modifiers...);
    }
    return Entity {};
}

// --- Cached recipe helper ----------------------------------------------------

namespace TemplatedDetail {

template <typename ComposeFn>
[[nodiscard]] inline auto SpawnCached(
    const Ctx&                  ctx,
    const COM::PrimitiveRecipe& recipe,
    const MeshOptions&          options,
    MaterialID                  explicitMaterial,
    const COM::MaterialConfig*  inlineMaterial,
    ComposeFn&&                 composeFn
) -> Entity {
    if (!Usable(ctx) || !ctx.cache) {
        return Entity {};
    }
    const auto mesh = ctx.cache->AcquirePrimitive(EffectiveRecipe(recipe, options));
    if (!mesh.HasValue()) {
        return Entity {};
    }

    MaterialID material      = explicitMaterial;
    MaterialID ownedMaterial {};
    if (inlineMaterial != nullptr) {
        const auto acquired = ctx.cache->AcquireMaterial(*inlineMaterial);
        if (!acquired.HasValue()) {
            ctx.cache->ReleaseMesh(mesh.Value().key);
            return Entity {};
        }
        material      = acquired.Value();
        ownedMaterial = acquired.Value();
    }

    const Entity entity = composeFn(mesh.Value().buffers, CullRadiusOf(mesh.Value().boundsRadius, options), material);
    if (!entity.IsValid()) {
        ctx.cache->ReleaseMesh(mesh.Value().key);
        if (ownedMaterial.IsValid()) {
            ctx.cache->ReleaseMaterial(ownedMaterial);
        }
        return Entity {};
    }

    // Attach lease binding last so any earlier failure rolls back synchronously
    // without risking double-release during deferred Despawn cleanup.
    const COM::AssetResourceBindingComponent binding {
        .meshKey     = mesh.Value().key,
        .materialKey = ownedMaterial,
    };
    if (ctx.entities->Attach(entity, binding) == nullptr) {
        ctx.entities->Despawn(entity);
        ctx.cache->ReleaseMesh(mesh.Value().key);
        if (ownedMaterial.IsValid()) {
            ctx.cache->ReleaseMaterial(ownedMaterial);
        }
        return Entity {};
    }
    return entity;
}

template <typename ComposeFn>
[[nodiscard]] inline auto SpawnScopedMesh(
    const Ctx&                          ctx,
    ResourceScope&                      scope,
    const GeometryPrimitives::MeshData& mesh,
    const MeshOptions&                  options,
    MaterialID                          explicitMaterial,
    const COM::MaterialConfig*          inlineMaterial,
    ComposeFn&&                         composeFn
) -> Entity {
    if (!Usable(ctx) || mesh.Empty()) {
        return Entity {};
    }
    MaterialID material = explicitMaterial;
    if (inlineMaterial != nullptr) {
        material = EnsureMaterial(ctx, scope, *inlineMaterial);
    }
    if (!material.IsValid()) {
        return Entity {};
    }
    const MeshBuffers uploaded = MeshUpload::Upload(
        *ctx.graphics,
        MeshUpload::Streams::From(mesh.positions, mesh.indices, mesh.tangentFrames, mesh.surfaces),
        MeshUpload::Options {.buildBLAS = options.buildBLAS}
    );
    if (!uploaded.Valid()) {
        return Entity {};
    }
    const Entity entity = composeFn(uploaded, CullRadiusOf(mesh, options), material);
    if (!entity.IsValid()) {
        MeshUpload::Destroy(*ctx.graphics, uploaded);
        return Entity {};
    }
    if (!scope.MatchesDevice() && scope.Empty()) {
        scope.Reset(*ctx.graphics);
    }
    (void)scope.Track(uploaded);
    return entity;
}

} // namespace TemplatedDetail

// --- Primary cached PrimitiveRecipe overloads (require `ctx.cache`) ----------

[[nodiscard]] inline auto Visual(
    const Ctx& ctx, const COM::PrimitiveRecipe& recipe, const MeshOptions& options, MaterialID material
) -> Entity {
    return TemplatedDetail::SpawnCached(ctx, recipe, options, material, nullptr, [&](const MeshBuffers& b, float r, MaterialID m) {
        return Compose(ctx, b, r, options, m);
    });
}

[[nodiscard]] inline auto Visual(
    const Ctx& ctx, const COM::PrimitiveRecipe& recipe, const MeshOptions& options, const COM::MaterialConfig& material
) -> Entity {
    return TemplatedDetail::SpawnCached(ctx, recipe, options, MaterialID {}, &material, [&](const MeshBuffers& b, float r, MaterialID m) {
        return Compose(ctx, b, r, options, m);
    });
}

template <Physics::StaticShape Shape, typename... Modifiers>
[[nodiscard]] inline auto Static(
    const Ctx& ctx, const COM::PrimitiveRecipe& recipe, const Shape& shape, const MeshOptions& options, MaterialID material,
    const Modifiers&... modifiers
) -> Entity {
    return TemplatedDetail::SpawnCached(ctx, recipe, options, material, nullptr, [&](const MeshBuffers& b, float r, MaterialID m) {
        return Static(ctx, b, r, shape, options, m, modifiers...);
    });
}

template <Physics::StaticShape Shape, typename... Modifiers>
[[nodiscard]] inline auto Static(
    const Ctx& ctx, const COM::PrimitiveRecipe& recipe, const Shape& shape, const MeshOptions& options,
    const COM::MaterialConfig& material, const Modifiers&... modifiers
) -> Entity {
    return TemplatedDetail::SpawnCached(ctx, recipe, options, MaterialID {}, &material, [&](const MeshBuffers& b, float r, MaterialID m) {
        return Static(ctx, b, r, shape, options, m, modifiers...);
    });
}

template <Physics::DynamicShape Shape, typename... Modifiers>
[[nodiscard]] inline auto Dynamic(
    const Ctx& ctx, const COM::PrimitiveRecipe& recipe, const Shape& shape, const MeshOptions& options, MaterialID material,
    const Modifiers&... modifiers
) -> Entity {
    return TemplatedDetail::SpawnCached(ctx, recipe, options, material, nullptr, [&](const MeshBuffers& b, float r, MaterialID m) {
        return Dynamic(ctx, b, r, shape, options, m, modifiers...);
    });
}

template <Physics::DynamicShape Shape, typename... Modifiers>
[[nodiscard]] inline auto Dynamic(
    const Ctx& ctx, const COM::PrimitiveRecipe& recipe, const Shape& shape, const MeshOptions& options,
    const COM::MaterialConfig& material, const Modifiers&... modifiers
) -> Entity {
    return TemplatedDetail::SpawnCached(ctx, recipe, options, MaterialID {}, &material, [&](const MeshBuffers& b, float r, MaterialID m) {
        return Dynamic(ctx, b, r, shape, options, m, modifiers...);
    });
}

template <Physics::DynamicShape Shape, typename... Modifiers>
[[nodiscard]] inline auto Kinematic(
    const Ctx& ctx, const COM::PrimitiveRecipe& recipe, const Shape& shape, const MeshOptions& options, MaterialID material,
    const Modifiers&... modifiers
) -> Entity {
    return TemplatedDetail::SpawnCached(ctx, recipe, options, material, nullptr, [&](const MeshBuffers& b, float r, MaterialID m) {
        return Kinematic(ctx, b, r, shape, options, m, modifiers...);
    });
}

template <Physics::DynamicShape Shape, typename... Modifiers>
[[nodiscard]] inline auto Kinematic(
    const Ctx& ctx, const COM::PrimitiveRecipe& recipe, const Shape& shape, const MeshOptions& options,
    const COM::MaterialConfig& material, const Modifiers&... modifiers
) -> Entity {
    return TemplatedDetail::SpawnCached(ctx, recipe, options, MaterialID {}, &material, [&](const MeshBuffers& b, float r, MaterialID m) {
        return Kinematic(ctx, b, r, shape, options, m, modifiers...);
    });
}

template <typename Shape, typename... Modifiers>
    requires Physics::StaticShape<Shape> && Physics::DynamicShape<Shape>
[[nodiscard]] inline auto Any(
    const Ctx& ctx, const COM::PrimitiveRecipe& recipe, const Shape& shape, BodyRole role, const MeshOptions& options,
    MaterialID material, const Modifiers&... modifiers
) -> Entity {
    return TemplatedDetail::SpawnCached(ctx, recipe, options, material, nullptr, [&](const MeshBuffers& b, float r, MaterialID m) {
        return Any(ctx, b, r, shape, role, options, m, modifiers...);
    });
}

template <typename Shape, typename... Modifiers>
    requires Physics::StaticShape<Shape> && Physics::DynamicShape<Shape>
[[nodiscard]] inline auto Any(
    const Ctx& ctx, const COM::PrimitiveRecipe& recipe, const Shape& shape, BodyRole role, const MeshOptions& options,
    const COM::MaterialConfig& material, const Modifiers&... modifiers
) -> Entity {
    return TemplatedDetail::SpawnCached(ctx, recipe, options, MaterialID {}, &material, [&](const MeshBuffers& b, float r, MaterialID m) {
        return Any(ctx, b, r, shape, role, options, m, modifiers...);
    });
}

// --- Scoped raw MeshData overloads (explicit ResourceScope required) ---------

[[nodiscard]] inline auto Visual(
    const Ctx& ctx, ResourceScope& scope, const GeometryPrimitives::MeshData& mesh, const MeshOptions& options, MaterialID material
) -> Entity {
    return TemplatedDetail::SpawnScopedMesh(ctx, scope, mesh, options, material, nullptr, [&](const MeshBuffers& b, float r, MaterialID m) {
        return Compose(ctx, b, r, options, m);
    });
}

[[nodiscard]] inline auto Visual(
    const Ctx& ctx, ResourceScope& scope, const GeometryPrimitives::MeshData& mesh, const MeshOptions& options,
    const COM::MaterialConfig& material
) -> Entity {
    return TemplatedDetail::SpawnScopedMesh(ctx, scope, mesh, options, MaterialID {}, &material, [&](const MeshBuffers& b, float r, MaterialID m) {
        return Compose(ctx, b, r, options, m);
    });
}

template <Physics::StaticShape Shape, typename... Modifiers>
[[nodiscard]] inline auto Static(
    const Ctx& ctx, ResourceScope& scope, const GeometryPrimitives::MeshData& mesh, const Shape& shape, const MeshOptions& options,
    MaterialID material, const Modifiers&... modifiers
) -> Entity {
    return TemplatedDetail::SpawnScopedMesh(ctx, scope, mesh, options, material, nullptr, [&](const MeshBuffers& b, float r, MaterialID m) {
        return Static(ctx, b, r, shape, options, m, modifiers...);
    });
}

template <Physics::StaticShape Shape, typename... Modifiers>
[[nodiscard]] inline auto Static(
    const Ctx& ctx, ResourceScope& scope, const GeometryPrimitives::MeshData& mesh, const Shape& shape, const MeshOptions& options,
    const COM::MaterialConfig& material, const Modifiers&... modifiers
) -> Entity {
    return TemplatedDetail::SpawnScopedMesh(ctx, scope, mesh, options, MaterialID {}, &material, [&](const MeshBuffers& b, float r, MaterialID m) {
        return Static(ctx, b, r, shape, options, m, modifiers...);
    });
}

template <Physics::DynamicShape Shape, typename... Modifiers>
[[nodiscard]] inline auto Dynamic(
    const Ctx& ctx, ResourceScope& scope, const GeometryPrimitives::MeshData& mesh, const Shape& shape, const MeshOptions& options,
    MaterialID material, const Modifiers&... modifiers
) -> Entity {
    return TemplatedDetail::SpawnScopedMesh(ctx, scope, mesh, options, material, nullptr, [&](const MeshBuffers& b, float r, MaterialID m) {
        return Dynamic(ctx, b, r, shape, options, m, modifiers...);
    });
}

template <Physics::DynamicShape Shape, typename... Modifiers>
[[nodiscard]] inline auto Dynamic(
    const Ctx& ctx, ResourceScope& scope, const GeometryPrimitives::MeshData& mesh, const Shape& shape, const MeshOptions& options,
    const COM::MaterialConfig& material, const Modifiers&... modifiers
) -> Entity {
    return TemplatedDetail::SpawnScopedMesh(ctx, scope, mesh, options, MaterialID {}, &material, [&](const MeshBuffers& b, float r, MaterialID m) {
        return Dynamic(ctx, b, r, shape, options, m, modifiers...);
    });
}

template <Physics::DynamicShape Shape, typename... Modifiers>
[[nodiscard]] inline auto Kinematic(
    const Ctx& ctx, ResourceScope& scope, const GeometryPrimitives::MeshData& mesh, const Shape& shape, const MeshOptions& options,
    MaterialID material, const Modifiers&... modifiers
) -> Entity {
    return TemplatedDetail::SpawnScopedMesh(ctx, scope, mesh, options, material, nullptr, [&](const MeshBuffers& b, float r, MaterialID m) {
        return Kinematic(ctx, b, r, shape, options, m, modifiers...);
    });
}

template <Physics::DynamicShape Shape, typename... Modifiers>
[[nodiscard]] inline auto Kinematic(
    const Ctx& ctx, ResourceScope& scope, const GeometryPrimitives::MeshData& mesh, const Shape& shape, const MeshOptions& options,
    const COM::MaterialConfig& material, const Modifiers&... modifiers
) -> Entity {
    return TemplatedDetail::SpawnScopedMesh(ctx, scope, mesh, options, MaterialID {}, &material, [&](const MeshBuffers& b, float r, MaterialID m) {
        return Kinematic(ctx, b, r, shape, options, m, modifiers...);
    });
}

template <typename Shape, typename... Modifiers>
    requires Physics::StaticShape<Shape> && Physics::DynamicShape<Shape>
[[nodiscard]] inline auto Any(
    const Ctx& ctx, ResourceScope& scope, const GeometryPrimitives::MeshData& mesh, const Shape& shape, BodyRole role,
    const MeshOptions& options, MaterialID material, const Modifiers&... modifiers
) -> Entity {
    return TemplatedDetail::SpawnScopedMesh(ctx, scope, mesh, options, material, nullptr, [&](const MeshBuffers& b, float r, MaterialID m) {
        return Any(ctx, b, r, shape, role, options, m, modifiers...);
    });
}

template <typename Shape, typename... Modifiers>
    requires Physics::StaticShape<Shape> && Physics::DynamicShape<Shape>
[[nodiscard]] inline auto Any(
    const Ctx& ctx, ResourceScope& scope, const GeometryPrimitives::MeshData& mesh, const Shape& shape, BodyRole role,
    const MeshOptions& options, const COM::MaterialConfig& material, const Modifiers&... modifiers
) -> Entity {
    return TemplatedDetail::SpawnScopedMesh(ctx, scope, mesh, options, MaterialID {}, &material, [&](const MeshBuffers& b, float r, MaterialID m) {
        return Any(ctx, b, r, shape, role, options, m, modifiers...);
    });
}

// --- Hybrid cached-or-scoped PrimitiveRecipe overloads -----------------------
// Uses ISceneResourceCache whenever `ctx.cache` is present; falls back cleanly
// to uploading into the caller's explicit ResourceScope in core-only hosts that
// run without zahlen_plugin_assets.

[[nodiscard]] inline auto Visual(
    const Ctx& ctx, ResourceScope& scope, const COM::PrimitiveRecipe& recipe, const MeshOptions& options, MaterialID material
) -> Entity {
    if (ctx.cache) {
        return Visual(ctx, recipe, options, material);
    }
    MeshOptions effective = options;
    effective.buildBLAS   = recipe.buildBLAS || options.buildBLAS;
    return Visual(ctx, scope, BuildGeometry(recipe), effective, material);
}

[[nodiscard]] inline auto Visual(
    const Ctx& ctx, ResourceScope& scope, const COM::PrimitiveRecipe& recipe, const MeshOptions& options,
    const COM::MaterialConfig& material
) -> Entity {
    if (ctx.cache) {
        return Visual(ctx, recipe, options, material);
    }
    MeshOptions effective = options;
    effective.buildBLAS   = recipe.buildBLAS || options.buildBLAS;
    return Visual(ctx, scope, BuildGeometry(recipe), effective, material);
}

template <Physics::StaticShape Shape, typename... Modifiers>
[[nodiscard]] inline auto Static(
    const Ctx& ctx, ResourceScope& scope, const COM::PrimitiveRecipe& recipe, const Shape& shape, const MeshOptions& options,
    MaterialID material, const Modifiers&... modifiers
) -> Entity {
    if (ctx.cache) {
        return Static(ctx, recipe, shape, options, material, modifiers...);
    }
    MeshOptions effective = options;
    effective.buildBLAS   = recipe.buildBLAS || options.buildBLAS;
    return Static(ctx, scope, BuildGeometry(recipe), shape, effective, material, modifiers...);
}

template <Physics::StaticShape Shape, typename... Modifiers>
[[nodiscard]] inline auto Static(
    const Ctx& ctx, ResourceScope& scope, const COM::PrimitiveRecipe& recipe, const Shape& shape, const MeshOptions& options,
    const COM::MaterialConfig& material, const Modifiers&... modifiers
) -> Entity {
    if (ctx.cache) {
        return Static(ctx, recipe, shape, options, material, modifiers...);
    }
    MeshOptions effective = options;
    effective.buildBLAS   = recipe.buildBLAS || options.buildBLAS;
    return Static(ctx, scope, BuildGeometry(recipe), shape, effective, material, modifiers...);
}

template <Physics::DynamicShape Shape, typename... Modifiers>
[[nodiscard]] inline auto Dynamic(
    const Ctx& ctx, ResourceScope& scope, const COM::PrimitiveRecipe& recipe, const Shape& shape, const MeshOptions& options,
    MaterialID material, const Modifiers&... modifiers
) -> Entity {
    if (ctx.cache) {
        return Dynamic(ctx, recipe, shape, options, material, modifiers...);
    }
    MeshOptions effective = options;
    effective.buildBLAS   = recipe.buildBLAS || options.buildBLAS;
    return Dynamic(ctx, scope, BuildGeometry(recipe), shape, effective, material, modifiers...);
}

template <Physics::DynamicShape Shape, typename... Modifiers>
[[nodiscard]] inline auto Dynamic(
    const Ctx& ctx, ResourceScope& scope, const COM::PrimitiveRecipe& recipe, const Shape& shape, const MeshOptions& options,
    const COM::MaterialConfig& material, const Modifiers&... modifiers
) -> Entity {
    if (ctx.cache) {
        return Dynamic(ctx, recipe, shape, options, material, modifiers...);
    }
    MeshOptions effective = options;
    effective.buildBLAS   = recipe.buildBLAS || options.buildBLAS;
    return Dynamic(ctx, scope, BuildGeometry(recipe), shape, effective, material, modifiers...);
}

template <Physics::DynamicShape Shape, typename... Modifiers>
[[nodiscard]] inline auto Kinematic(
    const Ctx& ctx, ResourceScope& scope, const COM::PrimitiveRecipe& recipe, const Shape& shape, const MeshOptions& options,
    MaterialID material, const Modifiers&... modifiers
) -> Entity {
    if (ctx.cache) {
        return Kinematic(ctx, recipe, shape, options, material, modifiers...);
    }
    MeshOptions effective = options;
    effective.buildBLAS   = recipe.buildBLAS || options.buildBLAS;
    return Kinematic(ctx, scope, BuildGeometry(recipe), shape, effective, material, modifiers...);
}

template <Physics::DynamicShape Shape, typename... Modifiers>
[[nodiscard]] inline auto Kinematic(
    const Ctx& ctx, ResourceScope& scope, const COM::PrimitiveRecipe& recipe, const Shape& shape, const MeshOptions& options,
    const COM::MaterialConfig& material, const Modifiers&... modifiers
) -> Entity {
    if (ctx.cache) {
        return Kinematic(ctx, recipe, shape, options, material, modifiers...);
    }
    MeshOptions effective = options;
    effective.buildBLAS   = recipe.buildBLAS || options.buildBLAS;
    return Kinematic(ctx, scope, BuildGeometry(recipe), shape, effective, material, modifiers...);
}

template <typename Shape, typename... Modifiers>
    requires Physics::StaticShape<Shape> && Physics::DynamicShape<Shape>
[[nodiscard]] inline auto Any(
    const Ctx& ctx, ResourceScope& scope, const COM::PrimitiveRecipe& recipe, const Shape& shape, BodyRole role,
    const MeshOptions& options, MaterialID material, const Modifiers&... modifiers
) -> Entity {
    if (ctx.cache) {
        return Any(ctx, recipe, shape, role, options, material, modifiers...);
    }
    MeshOptions effective = options;
    effective.buildBLAS   = recipe.buildBLAS || options.buildBLAS;
    return Any(ctx, scope, BuildGeometry(recipe), shape, role, effective, material, modifiers...);
}

template <typename Shape, typename... Modifiers>
    requires Physics::StaticShape<Shape> && Physics::DynamicShape<Shape>
[[nodiscard]] inline auto Any(
    const Ctx& ctx, ResourceScope& scope, const COM::PrimitiveRecipe& recipe, const Shape& shape, BodyRole role,
    const MeshOptions& options, const COM::MaterialConfig& material, const Modifiers&... modifiers
) -> Entity {
    if (ctx.cache) {
        return Any(ctx, recipe, shape, role, options, material, modifiers...);
    }
    MeshOptions effective = options;
    effective.buildBLAS   = recipe.buildBLAS || options.buildBLAS;
    return Any(ctx, scope, BuildGeometry(recipe), shape, role, effective, material, modifiers...);
}

} // namespace ZHLN::SceneSpawn
