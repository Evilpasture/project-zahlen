// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Toolkit/SceneSpawn/SceneSpawn.hpp
//
// Header-only stateful scene-primitive spawner over public COM seams. Resolves
// IEntities, IGraphicsDevice, ISimulation, and optional ISceneResourceCache
// once on construction or Reset(engine), eliminating per-call service queries
// and caller-maintained fallback caches:
//
//   1. Cached path (when ISceneResourceCache is registered):
//      acquires deduplicated meshes and inline materials from
//      ISceneResourceCache and attaches AssetResourceBindingComponent so
//      IEntityLifecycle releases them on Despawn()/ClearScene() and the cache
//      recovers them automatically across RecreateGraphicsDevice().
//   2. Deduplicated fallback path (when ISceneResourceCache is absent):
//      builds, uploads, and deduplicates PrimitiveRecipe meshes and
//      MaterialConfig materials inside this SceneSpawner's own generation-aware
//      ResourceScope. Materials are salted per SceneSpawner instance so two
//      independent spawners never unregister each other's materials. When
//      bound to an IEngine, the fallback cache resets automatically whenever
//      IEngine::DeviceGeneration() advances.
//   3. Custom MeshData & borrowed MeshBuffers paths:
//      raw GeometryPrimitives::MeshData is uploaded and tracked in this
//      spawner's ResourceScope; borrowed MeshBuffers + MaterialID compose an
//      entity whose GPU lifetime stays with the caller.
//
// Lifetime: when running without ISceneResourceCache (`!HasCache()`), keep the
// SceneSpawner alive at least as long as the entities it spawns, or transfer
// ownership out with TakeFallbackResources().
//
// Pure header-only upload + composition; holds no global cache state and pulls
// no codec or meshlet-cooking dependencies into zahlen_toolkit.

#include <Toolkit/Geometry/GeometryPrimitives.hpp>
#include <Toolkit/Graphics/MeshUpload.hpp>
#include <Toolkit/Graphics/ResourceScope.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/COM/ISceneResourceCache.hpp>
#include <Zahlen/COM/IServiceRegistry.hpp>
#include <Zahlen/COM/ISimulation.hpp>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Core/COM/Ref.hpp>
#include <Zahlen/Core/COM/Types.hpp>
#include <Zahlen/Core/Hash.hpp>
#include <Zahlen/Core/String.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include <Zahlen/Physics/PhysicsShapes.hpp>
#include <Zahlen/Physics/PhysicsValues.hpp>
#include <Zahlen/Render/RenderIDs.hpp>
#include <Zahlen/Render/Types.hpp>

#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <utility>

namespace ZHLN {

// Which body a scene asks for, as a value instead of a template argument.
enum class BodyRole : uint8_t {
    None = 0,
    Static,
    Dynamic,
    Kinematic,
};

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

class SceneSpawner {
  public:
    SceneSpawner() noexcept : _instanceSalt(NextInstanceSalt()) {}

    explicit SceneSpawner(IEngine& engine) noexcept : _instanceSalt(NextInstanceSalt()) {
        Reset(engine);
    }

    SceneSpawner(IEngine& engine, ISceneResourceCache& cache) noexcept : _instanceSalt(NextInstanceSalt()) {
        Reset(engine, cache);
    }

    // Engine-less binding (for callers holding raw subsystem refs without an
    // IEngine). Device-generation auto-reset is unavailable in this mode.
    SceneSpawner(
        IEntities&           entities,
        IGraphicsDevice&     graphics,
        ISimulation*         simulation = nullptr,
        ISceneResourceCache* cache      = nullptr
    ) noexcept
        : _entities(&entities),
          _graphics(&graphics),
          _simulation(simulation),
          _cache(cache),
          _fallbackScope(graphics),
          _instanceSalt(NextInstanceSalt()) {}

    ~SceneSpawner() noexcept = default;

    SceneSpawner(const SceneSpawner&)            = delete;
    auto operator=(const SceneSpawner&) -> SceneSpawner& = delete;

    SceneSpawner(SceneSpawner&& other) noexcept
        : _engine(std::move(other._engine)),
          _entities(std::exchange(other._entities, nullptr)),
          _graphics(std::exchange(other._graphics, nullptr)),
          _simulation(std::exchange(other._simulation, nullptr)),
          _cache(std::move(other._cache)),
          _fallbackScope(std::move(other._fallbackScope)),
          _fallbackMeshes(std::move(other._fallbackMeshes)),
          _fallbackMaterials(std::move(other._fallbackMaterials)),
          _instanceSalt(other._instanceSalt),
          _nextMaterialSeq(std::exchange(other._nextMaterialSeq, 0)) {
        other._fallbackMeshes.clear();
        other._fallbackMaterials.clear();
    }

    auto operator=(SceneSpawner&& other) noexcept -> SceneSpawner& {
        if (this == &other) {
            return *this;
        }
        Reset();
        _engine            = std::move(other._engine);
        _entities          = std::exchange(other._entities, nullptr);
        _graphics          = std::exchange(other._graphics, nullptr);
        _simulation        = std::exchange(other._simulation, nullptr);
        _cache             = std::move(other._cache);
        _fallbackScope     = std::move(other._fallbackScope);
        _fallbackMeshes    = std::move(other._fallbackMeshes);
        _fallbackMaterials = std::move(other._fallbackMaterials);
        _instanceSalt      = other._instanceSalt;
        _nextMaterialSeq   = std::exchange(other._nextMaterialSeq, 0);
        other._fallbackMeshes.clear();
        other._fallbackMaterials.clear();
        return *this;
    }

    // Releases any currently owned fallback GPU resources and binds to `engine`,
    // querying ISceneResourceCache once from engine.Services().
    void Reset(IEngine& engine) noexcept {
        _fallbackMeshes.clear();
        _fallbackMaterials.clear();
        _nextMaterialSeq = 0;
        _fallbackScope.Reset(engine);
        _engine     = COM::Ref<IEngine>(&engine);
        _entities   = engine.Entities();
        _graphics   = engine.Graphics();
        _simulation = engine.Simulation();
        _cache      = {};
        if (IServiceRegistry* services = engine.Services(); services != nullptr) {
            _cache = services->Query<ISceneResourceCache>();
        }
    }

    // Releases any currently owned fallback GPU resources and binds to `engine`
    // with an explicitly supplied ISceneResourceCache.
    void Reset(IEngine& engine, ISceneResourceCache& cache) noexcept {
        _fallbackMeshes.clear();
        _fallbackMaterials.clear();
        _nextMaterialSeq = 0;
        _fallbackScope.Reset(engine);
        _engine     = COM::Ref<IEngine>(&engine);
        _entities   = engine.Entities();
        _graphics   = engine.Graphics();
        _simulation = engine.Simulation();
        _cache      = COM::Ref<ISceneResourceCache>(&cache);
    }

    // Releases any owned fallback GPU resources and detaches from the engine.
    void Reset() noexcept {
        _fallbackMeshes.clear();
        _fallbackMaterials.clear();
        _nextMaterialSeq = 0;
        _fallbackScope.Reset();
        _cache      = {};
        _simulation = nullptr;
        _graphics   = nullptr;
        _entities   = nullptr;
        _engine     = {};
    }

    // Re-queries ISceneResourceCache from the bound engine's service registry
    // (useful if zahlen_plugin_assets is loaded after Reset(engine)).
    void RefreshCache() noexcept {
        if (_engine.Get() == nullptr) {
            return;
        }
        if (IServiceRegistry* services = _engine->Services(); services != nullptr) {
            _cache = services->Query<ISceneResourceCache>();
        } else {
            _cache = {};
        }
    }

    [[nodiscard]] auto Usable() const noexcept -> bool {
        return _entities != nullptr && _graphics != nullptr;
    }

    [[nodiscard]] auto HasCache() const noexcept -> bool {
        return static_cast<bool>(_cache);
    }

    [[nodiscard]] auto BoundEngine() const noexcept -> IEngine* {
        return _engine.Get();
    }

    [[nodiscard]] auto Cache() const noexcept -> ISceneResourceCache* {
        return _cache.Get();
    }

    [[nodiscard]] auto FallbackResources() const noexcept -> const ResourceScope& {
        return _fallbackScope;
    }

    // Transfers owned fallback GPU handles out (e.g., into Scene::Instance) and
    // clears this spawner's fallback deduplication maps.
    [[nodiscard]] auto TakeFallbackResources() noexcept -> ResourceScope {
        _fallbackMeshes.clear();
        _fallbackMaterials.clear();
        ResourceScope out = std::move(_fallbackScope);
        if (_engine.Get() != nullptr) {
            _fallbackScope.Reset(*_engine);
        } else if (_graphics != nullptr) {
            _fallbackScope.Reset(*_graphics);
        }
        return out;
    }

    // Builds CPU vertices for a PrimitiveRecipe.
    [[nodiscard]] static auto BuildGeometry(const PrimitiveRecipe& recipe) -> GeometryPrimitives::MeshData {
        switch (recipe.kind) {
            case PrimitiveKind::Box:
                return GeometryPrimitives::MakeBox(recipe.halfExtents, recipe.color);
            case PrimitiveKind::Plane:
                return GeometryPrimitives::MakePlane(recipe.radius, recipe.color);
            case PrimitiveKind::Sphere:
                return GeometryPrimitives::MakeSphere(recipe.radius, recipe.color);
            case PrimitiveKind::Cylinder:
                return GeometryPrimitives::MakeCylinder(recipe.radius, recipe.height, recipe.color);
            case PrimitiveKind::Cone:
                return GeometryPrimitives::MakeCone(recipe.radius, recipe.height, recipe.color);
            case PrimitiveKind::Tetrahedron:
                return GeometryPrimitives::MakeTetrahedron(recipe.color);
        }
        return {};
    }

    // Uploads raw procedural MeshData and tracks its buffers in this spawner's
    // generation-aware ResourceScope.
    [[nodiscard]] auto Upload(const GeometryPrimitives::MeshData& mesh, bool buildBLAS = false) -> COM::Result<MeshBuffers> {
        if (_graphics == nullptr) {
            return COM::Error::NullArgument;
        }
        if (mesh.Empty()) {
            return COM::Error::InvalidArgument;
        }
        SyncFallbackDevice();
        const auto uploaded = MeshUpload::Upload(
            *_graphics,
            MeshUpload::Streams::From(mesh.positions, mesh.indices, mesh.tangentFrames, mesh.surfaces),
            MeshUpload::Options {.buildBLAS = buildBLAS}
        );
        if (!uploaded.HasValue()) {
            return uploaded.Error();
        }
        return _fallbackScope.Track(uploaded.Value());
    }

    // Registers or reuses a deduplicated material owned by this spawner's
    // fallback ResourceScope, salted per SceneSpawner instance so independent
    // spawners never unregister each other's materials.
    [[nodiscard]] auto EnsureMaterial(const MaterialConfig& material = MaterialConfig::Basic()) -> COM::Result<MaterialID> {
        if (_graphics == nullptr) {
            return COM::Error::NullArgument;
        }
        SyncFallbackDevice();
        const MaterialKey key = MakeMaterialKey(material);
        if (const auto it = _fallbackMaterials.find(key); it != _fallbackMaterials.end()) {
            return it->second;
        }
        const MaterialID id  = AllocateFallbackMaterialID(key);
        const auto       reg = _graphics->RegisterMaterial(id, COM::InChain(material));
        if (!reg.HasValue()) {
            return reg.Error();
        }
        (void)_fallbackScope.Track(id);
        _fallbackMaterials.emplace(key, id);
        return id;
    }

    // Resolves a deduplicated fallback primitive upload owned by this spawner's
    // generation-aware ResourceScope (no ISceneResourceCache lease created).
    [[nodiscard]] auto AcquireFallbackMesh(const PrimitiveRecipe& recipe, bool buildBLAS = false)
        -> COM::Result<CachedMeshInfo> {
        if (_graphics == nullptr) {
            return COM::Error::NullArgument;
        }
        SyncFallbackDevice();
        PrimitiveRecipe effective = recipe;
        effective.buildBLAS       = recipe.buildBLAS || buildBLAS;
        const RecipeKey key       = MakeRecipeKey(effective);
        if (const auto it = _fallbackMeshes.find(key); it != _fallbackMeshes.end()) {
            return CachedMeshInfo {.buffers = it->second.buffers, .boundsRadius = it->second.boundsRadius};
        }
        const auto geometry = BuildGeometry(effective);
        if (geometry.Empty()) {
            return COM::Error::InvalidArgument;
        }
        const auto uploaded = MeshUpload::Upload(
            *_graphics,
            MeshUpload::Streams::From(geometry.positions, geometry.indices, geometry.tangentFrames, geometry.surfaces),
            MeshUpload::Options {.buildBLAS = effective.buildBLAS}
        );
        if (!uploaded.HasValue()) {
            return uploaded.Error();
        }
        const float radius = geometry.BoundsRadius();
        (void)_fallbackScope.Track(uploaded.Value());
        _fallbackMeshes.emplace(key, FallbackMesh {.buffers = uploaded.Value(), .boundsRadius = radius});
        return CachedMeshInfo {.buffers = uploaded.Value(), .boundsRadius = radius};
    }

    // --- Borrowed-buffer composition (caller owns `buffers` & `material`) ----

    auto Compose(const MeshBuffers& buffers, float cullRadius, const MeshOptions& options, MaterialID material) -> Entity {
        if (!Usable() || !material.IsValid() || !buffers.Valid()) {
            return Entity {};
        }
        float roughness = 0.5f;
        float metallic  = 0.0f;
        if (const auto found = _graphics->GetMaterial(material); found.HasValue()) {
            roughness = found.Value().roughness;
            metallic  = found.Value().metallic;
        }
        const FVec3  position = LocalPosition(options.pose);
        const Mat4x4 world    = ComposeTransform(position, options.pose.rotation, options.pose.scale);
        return _entities->Spawn(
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

    auto Visual(const MeshBuffers& buffers, float cullRadius, const MeshOptions& options, MaterialID material) -> Entity {
        return Compose(buffers, cullRadius, options, material);
    }

    template <Physics::StaticShape Shape, typename... Modifiers>
    auto Static(
        const MeshBuffers& buffers, float cullRadius, const Shape& shape, const MeshOptions& options, MaterialID material,
        const Modifiers&... modifiers
    ) -> Entity {
        const Entity entity = Compose(buffers, cullRadius, options, material);
        if (!entity.IsValid()) {
            return entity;
        }
        if (_simulation == nullptr) {
            _entities->Despawn(entity);
            return Entity {};
        }
        const auto body = _simulation->CreateStaticBody(shape, options.pose, modifiers...);
        if (!body.HasValue()) {
            _entities->Despawn(entity);
            return Entity {};
        }
        if (_entities->Attach(entity, Components::StaticBodyComponent {.bodyID = body.Value()}) == nullptr) {
            _simulation->DestroyBody(body.Value());
            _entities->Despawn(entity);
            return Entity {};
        }
        return entity;
    }

    template <Physics::DynamicShape Shape, typename... Modifiers>
    auto Dynamic(
        const MeshBuffers& buffers, float cullRadius, const Shape& shape, const MeshOptions& options, MaterialID material,
        const Modifiers&... modifiers
    ) -> Entity {
        const Entity entity = Compose(buffers, cullRadius, options, material);
        if (!entity.IsValid()) {
            return entity;
        }
        if (_simulation == nullptr) {
            _entities->Despawn(entity);
            return Entity {};
        }
        const auto body = _simulation->CreateDynamicBody(shape, options.pose, options.motion, modifiers...);
        if (!body.HasValue()) {
            _entities->Despawn(entity);
            return Entity {};
        }
        if (_entities->Attach(entity, Components::DynamicBodyComponent {.bodyID = body.Value()}) == nullptr) {
            _simulation->DestroyBody(body.Value());
            _entities->Despawn(entity);
            return Entity {};
        }
        return entity;
    }

    template <Physics::DynamicShape Shape, typename... Modifiers>
    auto Kinematic(
        const MeshBuffers& buffers, float cullRadius, const Shape& shape, const MeshOptions& options, MaterialID material,
        const Modifiers&... modifiers
    ) -> Entity {
        const Entity entity = Compose(buffers, cullRadius, options, material);
        if (!entity.IsValid()) {
            return entity;
        }
        if (_simulation == nullptr) {
            _entities->Despawn(entity);
            return Entity {};
        }
        const auto body = _simulation->CreateKinematicBody(shape, options.pose, modifiers...);
        if (!body.HasValue()) {
            _entities->Despawn(entity);
            return Entity {};
        }
        if (_entities->Attach(entity, Components::KinematicBodyComponent {.bodyID = body.Value()}) == nullptr) {
            _simulation->DestroyBody(body.Value());
            _entities->Despawn(entity);
            return Entity {};
        }
        return entity;
    }

    template <typename Shape, typename... Modifiers>
        requires Physics::StaticShape<Shape> && Physics::DynamicShape<Shape>
    auto Any(
        const MeshBuffers& buffers, float cullRadius, const Shape& shape, BodyRole role, const MeshOptions& options,
        MaterialID material, const Modifiers&... modifiers
    ) -> Entity {
        switch (role) {
            case BodyRole::None:
                return Compose(buffers, cullRadius, options, material);
            case BodyRole::Static:
                return Static(buffers, cullRadius, shape, options, material, modifiers...);
            case BodyRole::Dynamic:
                return Dynamic(buffers, cullRadius, shape, options, material, modifiers...);
            case BodyRole::Kinematic:
                return Kinematic(buffers, cullRadius, shape, options, material, modifiers...);
        }
        return Entity {};
    }

    // --- PrimitiveRecipe (ISceneResourceCache when present, else deduped fallback) ---

    auto Visual(
        const PrimitiveRecipe& recipe,
        const MeshOptions&     options  = {},
        const MaterialConfig&  material = MaterialConfig::Basic()
    ) -> Entity {
        return SpawnRecipe(recipe, options, MaterialID {}, &material, [&](const MeshBuffers& b, float r, MaterialID m) {
            return Compose(b, r, options, m);
        });
    }

    auto Visual(const PrimitiveRecipe& recipe, const MeshOptions& options, MaterialID material) -> Entity {
        return SpawnRecipe(recipe, options, material, nullptr, [&](const MeshBuffers& b, float r, MaterialID m) {
            return Compose(b, r, options, m);
        });
    }

    // Inferred physics-shape overloads:
    //   Box         -> Physics::Box {recipe.halfExtents}
    //   Sphere      -> Physics::Sphere {recipe.radius}
    //   Cylinder    -> Physics::Cylinder {.halfHeight = recipe.height * 0.5f, .radius = recipe.radius}
    //   Cone        -> inscribed Physics::Cylinder {.halfHeight = recipe.height * 0.5f, .radius = recipe.radius * 0.5f}
    //   Plane       -> Physics::Plane {} (Static / BodyRole::None only)
    //   Tetrahedron -> no inferred collider (use an explicit-shape overload)

    template <typename... Modifiers>
    auto Static(
        const PrimitiveRecipe& recipe,
        const MeshOptions&     options  = {},
        const MaterialConfig&  material = MaterialConfig::Basic(),
        const Modifiers&...    modifiers
    ) -> Entity {
        return SpawnInferred(recipe, BodyRole::Static, options, MaterialID {}, &material, modifiers...);
    }

    template <typename... Modifiers>
    auto Static(
        const PrimitiveRecipe& recipe,
        const MeshOptions&     options,
        MaterialID             material,
        const Modifiers&...    modifiers
    ) -> Entity {
        return SpawnInferred(recipe, BodyRole::Static, options, material, nullptr, modifiers...);
    }

    template <typename... Modifiers>
    auto Dynamic(
        const PrimitiveRecipe& recipe,
        const MeshOptions&     options  = {},
        const MaterialConfig&  material = MaterialConfig::Basic(),
        const Modifiers&...    modifiers
    ) -> Entity {
        return SpawnInferred(recipe, BodyRole::Dynamic, options, MaterialID {}, &material, modifiers...);
    }

    template <typename... Modifiers>
    auto Dynamic(
        const PrimitiveRecipe& recipe,
        const MeshOptions&     options,
        MaterialID             material,
        const Modifiers&...    modifiers
    ) -> Entity {
        return SpawnInferred(recipe, BodyRole::Dynamic, options, material, nullptr, modifiers...);
    }

    template <typename... Modifiers>
    auto Kinematic(
        const PrimitiveRecipe& recipe,
        const MeshOptions&     options  = {},
        const MaterialConfig&  material = MaterialConfig::Basic(),
        const Modifiers&...    modifiers
    ) -> Entity {
        return SpawnInferred(recipe, BodyRole::Kinematic, options, MaterialID {}, &material, modifiers...);
    }

    template <typename... Modifiers>
    auto Kinematic(
        const PrimitiveRecipe& recipe,
        const MeshOptions&     options,
        MaterialID             material,
        const Modifiers&...    modifiers
    ) -> Entity {
        return SpawnInferred(recipe, BodyRole::Kinematic, options, material, nullptr, modifiers...);
    }

    template <typename... Modifiers>
    auto Any(
        const PrimitiveRecipe& recipe,
        BodyRole               role,
        const MeshOptions&     options  = {},
        const MaterialConfig&  material = MaterialConfig::Basic(),
        const Modifiers&...    modifiers
    ) -> Entity {
        return SpawnInferred(recipe, role, options, MaterialID {}, &material, modifiers...);
    }

    template <typename... Modifiers>
    auto Any(
        const PrimitiveRecipe& recipe,
        BodyRole               role,
        const MeshOptions&     options,
        MaterialID             material,
        const Modifiers&...    modifiers
    ) -> Entity {
        return SpawnInferred(recipe, role, options, material, nullptr, modifiers...);
    }

    // Explicit physics-shape overloads (for shape/visual mismatches).

    template <Physics::StaticShape Shape, typename... Modifiers>
    auto Static(
        const PrimitiveRecipe& recipe,
        const Shape&           shape,
        const MeshOptions&     options  = {},
        const MaterialConfig&  material = MaterialConfig::Basic(),
        const Modifiers&...    modifiers
    ) -> Entity {
        return SpawnRecipe(recipe, options, MaterialID {}, &material, [&](const MeshBuffers& b, float r, MaterialID m) {
            return Static(b, r, shape, options, m, modifiers...);
        });
    }

    template <Physics::StaticShape Shape, typename... Modifiers>
    auto Static(
        const PrimitiveRecipe& recipe,
        const Shape&           shape,
        const MeshOptions&     options,
        MaterialID             material,
        const Modifiers&...    modifiers
    ) -> Entity {
        return SpawnRecipe(recipe, options, material, nullptr, [&](const MeshBuffers& b, float r, MaterialID m) {
            return Static(b, r, shape, options, m, modifiers...);
        });
    }

    template <Physics::DynamicShape Shape, typename... Modifiers>
    auto Dynamic(
        const PrimitiveRecipe& recipe,
        const Shape&           shape,
        const MeshOptions&     options  = {},
        const MaterialConfig&  material = MaterialConfig::Basic(),
        const Modifiers&...    modifiers
    ) -> Entity {
        return SpawnRecipe(recipe, options, MaterialID {}, &material, [&](const MeshBuffers& b, float r, MaterialID m) {
            return Dynamic(b, r, shape, options, m, modifiers...);
        });
    }

    template <Physics::DynamicShape Shape, typename... Modifiers>
    auto Dynamic(
        const PrimitiveRecipe& recipe,
        const Shape&           shape,
        const MeshOptions&     options,
        MaterialID             material,
        const Modifiers&...    modifiers
    ) -> Entity {
        return SpawnRecipe(recipe, options, material, nullptr, [&](const MeshBuffers& b, float r, MaterialID m) {
            return Dynamic(b, r, shape, options, m, modifiers...);
        });
    }

    template <Physics::DynamicShape Shape, typename... Modifiers>
    auto Kinematic(
        const PrimitiveRecipe& recipe,
        const Shape&           shape,
        const MeshOptions&     options  = {},
        const MaterialConfig&  material = MaterialConfig::Basic(),
        const Modifiers&...    modifiers
    ) -> Entity {
        return SpawnRecipe(recipe, options, MaterialID {}, &material, [&](const MeshBuffers& b, float r, MaterialID m) {
            return Kinematic(b, r, shape, options, m, modifiers...);
        });
    }

    template <Physics::DynamicShape Shape, typename... Modifiers>
    auto Kinematic(
        const PrimitiveRecipe& recipe,
        const Shape&           shape,
        const MeshOptions&     options,
        MaterialID             material,
        const Modifiers&...    modifiers
    ) -> Entity {
        return SpawnRecipe(recipe, options, material, nullptr, [&](const MeshBuffers& b, float r, MaterialID m) {
            return Kinematic(b, r, shape, options, m, modifiers...);
        });
    }

    template <typename Shape, typename... Modifiers>
        requires Physics::StaticShape<Shape> && Physics::DynamicShape<Shape>
    auto Any(
        const PrimitiveRecipe& recipe,
        const Shape&           shape,
        BodyRole               role,
        const MeshOptions&     options  = {},
        const MaterialConfig&  material = MaterialConfig::Basic(),
        const Modifiers&...    modifiers
    ) -> Entity {
        return SpawnRecipe(recipe, options, MaterialID {}, &material, [&](const MeshBuffers& b, float r, MaterialID m) {
            return Any(b, r, shape, role, options, m, modifiers...);
        });
    }

    template <typename Shape, typename... Modifiers>
        requires Physics::StaticShape<Shape> && Physics::DynamicShape<Shape>
    auto Any(
        const PrimitiveRecipe& recipe,
        const Shape&           shape,
        BodyRole               role,
        const MeshOptions&     options,
        MaterialID             material,
        const Modifiers&...    modifiers
    ) -> Entity {
        return SpawnRecipe(recipe, options, material, nullptr, [&](const MeshBuffers& b, float r, MaterialID m) {
            return Any(b, r, shape, role, options, m, modifiers...);
        });
    }

    // --- Custom procedural MeshData (tracked in this spawner's ResourceScope) ---

    auto Visual(
        const GeometryPrimitives::MeshData& mesh,
        const MeshOptions&                  options  = {},
        const MaterialConfig&               material = MaterialConfig::Basic()
    ) -> Entity {
        return SpawnMeshData(mesh, options, MaterialID {}, &material, [&](const MeshBuffers& b, float r, MaterialID m) {
            return Compose(b, r, options, m);
        });
    }

    auto Visual(const GeometryPrimitives::MeshData& mesh, const MeshOptions& options, MaterialID material) -> Entity {
        return SpawnMeshData(mesh, options, material, nullptr, [&](const MeshBuffers& b, float r, MaterialID m) {
            return Compose(b, r, options, m);
        });
    }

    template <Physics::StaticShape Shape, typename... Modifiers>
    auto Static(
        const GeometryPrimitives::MeshData& mesh,
        const Shape&                        shape,
        const MeshOptions&                  options  = {},
        const MaterialConfig&               material = MaterialConfig::Basic(),
        const Modifiers&...                 modifiers
    ) -> Entity {
        return SpawnMeshData(mesh, options, MaterialID {}, &material, [&](const MeshBuffers& b, float r, MaterialID m) {
            return Static(b, r, shape, options, m, modifiers...);
        });
    }

    template <Physics::StaticShape Shape, typename... Modifiers>
    auto Static(
        const GeometryPrimitives::MeshData& mesh,
        const Shape&                        shape,
        const MeshOptions&                  options,
        MaterialID                          material,
        const Modifiers&...                 modifiers
    ) -> Entity {
        return SpawnMeshData(mesh, options, material, nullptr, [&](const MeshBuffers& b, float r, MaterialID m) {
            return Static(b, r, shape, options, m, modifiers...);
        });
    }

    template <Physics::DynamicShape Shape, typename... Modifiers>
    auto Dynamic(
        const GeometryPrimitives::MeshData& mesh,
        const Shape&                        shape,
        const MeshOptions&                  options  = {},
        const MaterialConfig&               material = MaterialConfig::Basic(),
        const Modifiers&...                 modifiers
    ) -> Entity {
        return SpawnMeshData(mesh, options, MaterialID {}, &material, [&](const MeshBuffers& b, float r, MaterialID m) {
            return Dynamic(b, r, shape, options, m, modifiers...);
        });
    }

    template <Physics::DynamicShape Shape, typename... Modifiers>
    auto Dynamic(
        const GeometryPrimitives::MeshData& mesh,
        const Shape&                        shape,
        const MeshOptions&                  options,
        MaterialID                          material,
        const Modifiers&...                 modifiers
    ) -> Entity {
        return SpawnMeshData(mesh, options, material, nullptr, [&](const MeshBuffers& b, float r, MaterialID m) {
            return Dynamic(b, r, shape, options, m, modifiers...);
        });
    }

    template <Physics::DynamicShape Shape, typename... Modifiers>
    auto Kinematic(
        const GeometryPrimitives::MeshData& mesh,
        const Shape&                        shape,
        const MeshOptions&                  options  = {},
        const MaterialConfig&               material = MaterialConfig::Basic(),
        const Modifiers&...                 modifiers
    ) -> Entity {
        return SpawnMeshData(mesh, options, MaterialID {}, &material, [&](const MeshBuffers& b, float r, MaterialID m) {
            return Kinematic(b, r, shape, options, m, modifiers...);
        });
    }

    template <Physics::DynamicShape Shape, typename... Modifiers>
    auto Kinematic(
        const GeometryPrimitives::MeshData& mesh,
        const Shape&                        shape,
        const MeshOptions&                  options,
        MaterialID                          material,
        const Modifiers&...                 modifiers
    ) -> Entity {
        return SpawnMeshData(mesh, options, material, nullptr, [&](const MeshBuffers& b, float r, MaterialID m) {
            return Kinematic(b, r, shape, options, m, modifiers...);
        });
    }

    template <typename Shape, typename... Modifiers>
        requires Physics::StaticShape<Shape> && Physics::DynamicShape<Shape>
    auto Any(
        const GeometryPrimitives::MeshData& mesh,
        const Shape&                        shape,
        BodyRole                            role,
        const MeshOptions&                  options  = {},
        const MaterialConfig&               material = MaterialConfig::Basic(),
        const Modifiers&...                 modifiers
    ) -> Entity {
        return SpawnMeshData(mesh, options, MaterialID {}, &material, [&](const MeshBuffers& b, float r, MaterialID m) {
            return Any(b, r, shape, role, options, m, modifiers...);
        });
    }

    template <typename Shape, typename... Modifiers>
        requires Physics::StaticShape<Shape> && Physics::DynamicShape<Shape>
    auto Any(
        const GeometryPrimitives::MeshData& mesh,
        const Shape&                        shape,
        BodyRole                            role,
        const MeshOptions&                  options,
        MaterialID                          material,
        const Modifiers&...                 modifiers
    ) -> Entity {
        return SpawnMeshData(mesh, options, material, nullptr, [&](const MeshBuffers& b, float r, MaterialID m) {
            return Any(b, r, shape, role, options, m, modifiers...);
        });
    }

  private:
    struct FallbackMesh {
        MeshBuffers buffers {};
        float       boundsRadius = 0.0f;
    };

    struct RecipeKey {
        uint8_t  kind          = 0;
        uint8_t  buildBLAS     = 0;
        uint8_t  buildMeshlets = 0;
        uint32_t dim0          = 0;
        uint32_t dim1          = 0;
        uint32_t dim2          = 0;
        uint32_t color0        = 0;
        uint32_t color1        = 0;
        uint32_t color2        = 0;
        uint32_t color3        = 0;

        constexpr auto operator==(const RecipeKey&) const noexcept -> bool = default;
    };

    struct RecipeKeyHash {
        [[nodiscard]] auto operator()(const RecipeKey& k) const noexcept -> std::size_t {
            std::size_t seed = static_cast<std::size_t>(Hash64("ZHLN::SceneSpawner::RecipeKey::v1"));
            HashCombine(seed, static_cast<std::size_t>(k.kind));
            HashCombine(seed, static_cast<std::size_t>(k.buildBLAS));
            HashCombine(seed, static_cast<std::size_t>(k.buildMeshlets));
            HashCombine(seed, static_cast<std::size_t>(k.dim0));
            HashCombine(seed, static_cast<std::size_t>(k.dim1));
            HashCombine(seed, static_cast<std::size_t>(k.dim2));
            HashCombine(seed, static_cast<std::size_t>(k.color0));
            HashCombine(seed, static_cast<std::size_t>(k.color1));
            HashCombine(seed, static_cast<std::size_t>(k.color2));
            HashCombine(seed, static_cast<std::size_t>(k.color3));
            return seed;
        }
    };

    struct MaterialKey {
        uint32_t baseColor0        = 0;
        uint32_t baseColor1        = 0;
        uint32_t baseColor2        = 0;
        uint32_t baseColor3        = 0;
        uint32_t emissive0         = 0;
        uint32_t emissive1         = 0;
        uint32_t emissive2         = 0;
        uint32_t metallic          = 0;
        uint32_t roughness         = 0;
        uint32_t normalScale       = 0;
        uint32_t occlusionStrength = 0;
        uint32_t alphaCutoff       = 0;
        uint64_t albedoMap         = 0;
        uint64_t normalMap         = 0;
        uint64_t pbrMap            = 0;
        uint64_t emissiveMap       = 0;
        uint64_t occlusionMap      = 0;
        uint8_t  alphaMode         = 0;
        uint8_t  doubleSided       = 0;
        uint8_t  unlit             = 0;

        constexpr auto operator==(const MaterialKey&) const noexcept -> bool = default;
    };

    struct MaterialKeyHash {
        [[nodiscard]] auto operator()(const MaterialKey& k) const noexcept -> std::size_t {
            std::size_t seed = static_cast<std::size_t>(Hash64("ZHLN::SceneSpawner::MaterialKey::v1"));
            HashCombine(seed, static_cast<std::size_t>(k.baseColor0));
            HashCombine(seed, static_cast<std::size_t>(k.baseColor1));
            HashCombine(seed, static_cast<std::size_t>(k.baseColor2));
            HashCombine(seed, static_cast<std::size_t>(k.baseColor3));
            HashCombine(seed, static_cast<std::size_t>(k.emissive0));
            HashCombine(seed, static_cast<std::size_t>(k.emissive1));
            HashCombine(seed, static_cast<std::size_t>(k.emissive2));
            HashCombine(seed, static_cast<std::size_t>(k.metallic));
            HashCombine(seed, static_cast<std::size_t>(k.roughness));
            HashCombine(seed, static_cast<std::size_t>(k.normalScale));
            HashCombine(seed, static_cast<std::size_t>(k.occlusionStrength));
            HashCombine(seed, static_cast<std::size_t>(k.alphaCutoff));
            HashCombine(seed, static_cast<std::size_t>(k.albedoMap));
            HashCombine(seed, static_cast<std::size_t>(k.normalMap));
            HashCombine(seed, static_cast<std::size_t>(k.pbrMap));
            HashCombine(seed, static_cast<std::size_t>(k.emissiveMap));
            HashCombine(seed, static_cast<std::size_t>(k.occlusionMap));
            HashCombine(seed, static_cast<std::size_t>(k.alphaMode));
            HashCombine(seed, static_cast<std::size_t>(k.doubleSided));
            HashCombine(seed, static_cast<std::size_t>(k.unlit));
            return seed;
        }
    };

    // Normalizes -0.0f to +0.0f so equivalent values share one content key.
    [[nodiscard]] static auto ScalarBits(float value) noexcept -> uint32_t {
        return std::bit_cast<uint32_t>(value == 0.0f ? 0.0f : value);
    }

    [[nodiscard]] static auto LocalPosition(const Physics::Pose& pose) noexcept -> FVec3 {
        return FVec3 {
            static_cast<float>(pose.position.x),
            static_cast<float>(pose.position.y),
            static_cast<float>(pose.position.z),
        };
    }

    [[nodiscard]] static auto MaxScale(const Physics::Pose& pose) noexcept -> float {
        const float sx  = pose.scale.x < 0.0f ? -pose.scale.x : pose.scale.x;
        const float sy  = pose.scale.y < 0.0f ? -pose.scale.y : pose.scale.y;
        const float sz  = pose.scale.z < 0.0f ? -pose.scale.z : pose.scale.z;
        const float max = sx > sy ? sx : sy;
        return sz > max ? sz : max;
    }

    [[nodiscard]] static auto CullRadiusOf(float meshBoundsRadius, const MeshOptions& options) noexcept -> float {
        if (options.cullRadius >= 0.0f) {
            return options.cullRadius;
        }
        return meshBoundsRadius * MaxScale(options.pose);
    }

    [[nodiscard]] static auto EffectiveRecipe(const PrimitiveRecipe& recipe, const MeshOptions& options) noexcept
        -> PrimitiveRecipe {
        PrimitiveRecipe effective = recipe;
        effective.buildBLAS       = recipe.buildBLAS || options.buildBLAS;
        return effective;
    }

    [[nodiscard]] static auto MakeRecipeKey(const PrimitiveRecipe& recipe) noexcept -> RecipeKey {
        RecipeKey key {
            .kind          = static_cast<uint8_t>(recipe.kind),
            .buildBLAS     = static_cast<uint8_t>(recipe.buildBLAS ? 1U : 0U),
            .buildMeshlets = static_cast<uint8_t>(recipe.buildMeshlets ? 1U : 0U),
            .color0        = ScalarBits(recipe.color.x),
            .color1        = ScalarBits(recipe.color.y),
            .color2        = ScalarBits(recipe.color.z),
            .color3        = ScalarBits(recipe.color.w),
        };
        switch (recipe.kind) {
            case PrimitiveKind::Box:
                key.dim0 = ScalarBits(recipe.halfExtents.x);
                key.dim1 = ScalarBits(recipe.halfExtents.y);
                key.dim2 = ScalarBits(recipe.halfExtents.z);
                break;
            case PrimitiveKind::Plane:
            case PrimitiveKind::Sphere:
                key.dim0 = ScalarBits(recipe.radius);
                break;
            case PrimitiveKind::Cylinder:
            case PrimitiveKind::Cone:
                key.dim0 = ScalarBits(recipe.radius);
                key.dim1 = ScalarBits(recipe.height);
                break;
            case PrimitiveKind::Tetrahedron:
                break;
        }
        return key;
    }

    [[nodiscard]] static auto MakeMaterialKey(const MaterialConfig& material) noexcept -> MaterialKey {
        return MaterialKey {
            .baseColor0        = ScalarBits(material.baseColor.x),
            .baseColor1        = ScalarBits(material.baseColor.y),
            .baseColor2        = ScalarBits(material.baseColor.z),
            .baseColor3        = ScalarBits(material.baseColor.w),
            .emissive0         = ScalarBits(material.emissive.x),
            .emissive1         = ScalarBits(material.emissive.y),
            .emissive2         = ScalarBits(material.emissive.z),
            .metallic          = ScalarBits(material.metallic),
            .roughness         = ScalarBits(material.roughness),
            .normalScale       = ScalarBits(material.normalScale),
            .occlusionStrength = ScalarBits(material.occlusionStrength),
            .alphaCutoff       = ScalarBits(material.alphaCutoff),
            .albedoMap         = material.albedoMap.raw,
            .normalMap         = material.normalMap.raw,
            .pbrMap            = material.pbrMap.raw,
            .emissiveMap       = material.emissiveMap.raw,
            .occlusionMap      = material.occlusionMap.raw,
            .alphaMode         = static_cast<uint8_t>(material.alphaMode),
            .doubleSided       = static_cast<uint8_t>(material.doubleSided ? 1U : 0U),
            .unlit             = static_cast<uint8_t>(material.unlit ? 1U : 0U),
        };
    }

    [[nodiscard]] static auto NextInstanceSalt() noexcept -> uint64_t {
        static std::atomic<uint64_t> counter {1};
        std::size_t                  seed = static_cast<std::size_t>(Hash64("ZHLN::SceneSpawner::Instance::v1"));
        // Mix the counter's address so distinct DSOs never share a salt sequence.
        HashCombine(seed, static_cast<std::size_t>(reinterpret_cast<std::uintptr_t>(&counter)));
        HashCombine(seed, static_cast<std::size_t>(counter.fetch_add(1, std::memory_order_relaxed)));
        return static_cast<uint64_t>(seed == 0 ? 1U : seed);
    }

    [[nodiscard]] auto AllocateFallbackMaterialID(const MaterialKey& key) noexcept -> MaterialID {
        const std::size_t base = MaterialKeyHash {}(key);
        for (;;) {
            std::size_t seed = base;
            HashCombine(seed, static_cast<std::size_t>(_instanceSalt));
            HashCombine(seed, static_cast<std::size_t>(_nextMaterialSeq++));
            const uint64_t   raw = static_cast<uint64_t>(seed);
            const MaterialID candidate {raw == 0 ? 1ULL : raw};
            if (!_graphics->GetMaterial(candidate).HasValue()) {
                return candidate;
            }
        }
    }

    void SyncFallbackDevice() noexcept {
        if (_fallbackScope.SyncGeneration()) {
            _graphics = _engine->Graphics();
            _fallbackMeshes.clear();
            _fallbackMaterials.clear();
            _nextMaterialSeq = 0;
        }
    }

    template <typename ComposeFn>
    auto SpawnRecipe(
        const PrimitiveRecipe& recipe,
        const MeshOptions&     options,
        MaterialID             explicitMaterial,
        const MaterialConfig*  inlineMaterial,
        ComposeFn&&            composeFn
    ) -> Entity {
        if (!Usable()) {
            return Entity {};
        }
        const PrimitiveRecipe effective = EffectiveRecipe(recipe, options);
        if (_cache) {
            const auto mesh = _cache->AcquirePrimitive(effective);
            if (!mesh.HasValue()) {
                return Entity {};
            }

            MaterialID material      = explicitMaterial;
            MaterialID ownedMaterial {};
            if (inlineMaterial != nullptr) {
                const auto acquired = _cache->AcquireMaterial(*inlineMaterial);
                if (!acquired.HasValue()) {
                    _cache->ReleaseMesh(mesh.Value().key);
                    return Entity {};
                }
                material      = acquired.Value();
                ownedMaterial = acquired.Value();
            }

            const Entity entity = composeFn(mesh.Value().buffers, CullRadiusOf(mesh.Value().boundsRadius, options), material);
            if (!entity.IsValid()) {
                _cache->ReleaseMesh(mesh.Value().key);
                if (ownedMaterial.IsValid()) {
                    _cache->ReleaseMaterial(ownedMaterial);
                }
                return Entity {};
            }

            // Attach lease binding last so any earlier failure rolls back
            // synchronously without risking double-release on deferred Despawn.
            const AssetResourceBindingComponent binding {
                .meshKey     = mesh.Value().key,
                .materialKey = ownedMaterial,
            };
            if (_entities->Attach(entity, binding) == nullptr) {
                _entities->Despawn(entity);
                _cache->ReleaseMesh(mesh.Value().key);
                if (ownedMaterial.IsValid()) {
                    _cache->ReleaseMaterial(ownedMaterial);
                }
                return Entity {};
            }
            return entity;
        }

        // Core-only fallback: deduplicate primitive mesh & salted inline material
        // inside this spawner's generation-aware ResourceScope.
        const auto mesh = AcquireFallbackMesh(effective);
        if (!mesh.HasValue()) {
            return Entity {};
        }
        MaterialID material = explicitMaterial;
        if (inlineMaterial != nullptr) {
            const auto ensured = EnsureMaterial(*inlineMaterial);
            if (!ensured.HasValue()) {
                return Entity {};
            }
            material = ensured.Value();
        }
        if (!material.IsValid()) {
            return Entity {};
        }
        return composeFn(mesh.Value().buffers, CullRadiusOf(mesh.Value().boundsRadius, options), material);
    }

    template <typename ComposeFn>
    auto SpawnMeshData(
        const GeometryPrimitives::MeshData& mesh,
        const MeshOptions&                  options,
        MaterialID                          explicitMaterial,
        const MaterialConfig*               inlineMaterial,
        ComposeFn&&                         composeFn
    ) -> Entity {
        if (!Usable() || mesh.Empty()) {
            return Entity {};
        }
        SyncFallbackDevice();
        MaterialID material = explicitMaterial;
        if (inlineMaterial != nullptr) {
            const auto ensured = EnsureMaterial(*inlineMaterial);
            if (!ensured.HasValue()) {
                return Entity {};
            }
            material = ensured.Value();
        }
        if (!material.IsValid()) {
            return Entity {};
        }
        const auto uploaded = MeshUpload::Upload(
            *_graphics,
            MeshUpload::Streams::From(mesh.positions, mesh.indices, mesh.tangentFrames, mesh.surfaces),
            MeshUpload::Options {.buildBLAS = options.buildBLAS}
        );
        if (!uploaded.HasValue()) {
            return Entity {};
        }
        const Entity entity = composeFn(uploaded.Value(), CullRadiusOf(mesh.BoundsRadius(), options), material);
        if (!entity.IsValid()) {
            MeshUpload::Destroy(*_graphics, uploaded.Value());
            return Entity {};
        }
        (void)_fallbackScope.Track(uploaded.Value());
        return entity;
    }

    template <typename... Modifiers>
    auto SpawnInferred(
        const PrimitiveRecipe& recipe,
        BodyRole               role,
        const MeshOptions&     options,
        MaterialID             explicitMaterial,
        const MaterialConfig*  inlineMaterial,
        const Modifiers&...    modifiers
    ) -> Entity {
        if (role == BodyRole::None) {
            return SpawnRecipe(recipe, options, explicitMaterial, inlineMaterial, [&](const MeshBuffers& b, float r, MaterialID m) {
                return Compose(b, r, options, m);
            });
        }
        switch (recipe.kind) {
            case PrimitiveKind::Box: {
                const Physics::Box shape {recipe.halfExtents};
                return SpawnRecipe(recipe, options, explicitMaterial, inlineMaterial, [&](const MeshBuffers& b, float r, MaterialID m) {
                    return Any(b, r, shape, role, options, m, modifiers...);
                });
            }
            case PrimitiveKind::Plane: {
                if (role != BodyRole::Static) {
                    return Entity {};
                }
                const Physics::Plane shape {};
                return SpawnRecipe(recipe, options, explicitMaterial, inlineMaterial, [&](const MeshBuffers& b, float r, MaterialID m) {
                    return Static(b, r, shape, options, m, modifiers...);
                });
            }
            case PrimitiveKind::Sphere: {
                const Physics::Sphere shape {recipe.radius};
                return SpawnRecipe(recipe, options, explicitMaterial, inlineMaterial, [&](const MeshBuffers& b, float r, MaterialID m) {
                    return Any(b, r, shape, role, options, m, modifiers...);
                });
            }
            case PrimitiveKind::Cylinder: {
                const Physics::Cylinder shape {.halfHeight = recipe.height * 0.5f, .radius = recipe.radius};
                return SpawnRecipe(recipe, options, explicitMaterial, inlineMaterial, [&](const MeshBuffers& b, float r, MaterialID m) {
                    return Any(b, r, shape, role, options, m, modifiers...);
                });
            }
            case PrimitiveKind::Cone: {
                // Cones have no dedicated physics primitive; match the engine's
                // inscribed cylinder convention.
                const Physics::Cylinder shape {.halfHeight = recipe.height * 0.5f, .radius = recipe.radius * 0.5f};
                return SpawnRecipe(recipe, options, explicitMaterial, inlineMaterial, [&](const MeshBuffers& b, float r, MaterialID m) {
                    return Any(b, r, shape, role, options, m, modifiers...);
                });
            }
            case PrimitiveKind::Tetrahedron:
                return Entity {};
        }
        return Entity {};
    }

    COM::Ref<IEngine>                                               _engine {};
    IEntities*                                                      _entities   = nullptr;
    IGraphicsDevice*                                                _graphics   = nullptr;
    ISimulation*                                                    _simulation = nullptr;
    COM::Ref<ISceneResourceCache>                                   _cache {};
    ResourceScope                                                   _fallbackScope {};
    std::unordered_map<RecipeKey, FallbackMesh, RecipeKeyHash>      _fallbackMeshes {};
    std::unordered_map<MaterialKey, MaterialID, MaterialKeyHash>    _fallbackMaterials {};
    uint64_t                                                        _instanceSalt    = 0;
    uint64_t                                                        _nextMaterialSeq = 0;
};

} // namespace ZHLN
