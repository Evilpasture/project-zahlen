// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Flat COM service contract for refcounted primitive/procedural mesh geometry
// and inline material caching, automatic entity teardown via IEntityLifecycle,
// and single-point device-lost recovery.
//
// Implemented outside src/ in plugins/Assets/ (co-hosted alongside
// IAssetLibrary in zahlen_plugin_assets, or installed in static hosts via
// the host composition at startup).
//
// Ownership and Detach / overwrite rule:
//   * Every entity bound via BindEntity() / RebindEntityMesh() / BindEntityLODs()
//     is tracked internally by ISceneResourceCache and released automatically on
//     entity Despawn() and ClearScene().
//   * IEntityLifecycle fires only on entity Despawn() and ClearScene().
//     Callers that manually call IEntities::Detach<MeshComponent>(entity) or
//     overwrite MeshComponent::buffers in place MUST call RebindEntityMesh()
//     (or pair RetainMesh()/ReleaseMesh() explicitly) so leases stay balanced.

#include <Zahlen/COM/AssetTypes.hpp>
#include <Zahlen/COM/GraphicsTypes.hpp>
#include <Zahlen/COM/Types.hpp>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Core/COM/IObject.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <Zahlen/Core/COM/Types.hpp>
#include <Zahlen/ECS/Entity.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/Physics/PhysicsValues.hpp>
#include <Zahlen/Math/Vec4.hpp>
#include <Zahlen/Render/RenderComponents.hpp>
#include <Zahlen/Render/RenderIDs.hpp>
#include <Zahlen/Render/Types.hpp>
#include <array>
#include <cstdint>
#include <type_traits>

namespace ZHLN {

enum class PrimitiveKind : uint8_t {
    Box         = 0,
    Plane       = 1,
    Sphere      = 2,
    Cylinder    = 3,
    Cone        = 4,
    Tetrahedron = 5,
};

// Fixed-layout POD recipe describing a procedural primitive mesh. Unused
// dimension fields for a given `kind` are ignored during canonical hashing so
// identical primitives deduplicate to a single GPU upload regardless of how
// unused fields were initialized.
struct PrimitiveRecipe {
    PrimitiveKind kind          = PrimitiveKind::Box;
    bool          buildBLAS     = false;
    bool          buildMeshlets = false;
    uint8_t       reserved0     = 0;
    ZHLN::FVec3   halfExtents   = {0.5f, 0.5f, 0.5f};
    float         radius        = 0.5f; // Plane stores half-extent/extent here.
    float         height        = 1.0f;
    ZHLN::FVec4   color         = {1.0f, 1.0f, 1.0f, 1.0f};

    [[nodiscard]] static constexpr auto Box(
        ZHLN::FVec3 halfExtents   = {0.5f, 0.5f, 0.5f},
        ZHLN::FVec4 color         = {1.0f, 1.0f, 1.0f, 1.0f},
        bool        buildBLAS     = false,
        bool        buildMeshlets = false
    ) noexcept -> PrimitiveRecipe {
        return PrimitiveRecipe {
            .kind          = PrimitiveKind::Box,
            .buildBLAS     = buildBLAS,
            .buildMeshlets = buildMeshlets,
            .halfExtents   = halfExtents,
            .radius        = 0.0f,
            .height        = 0.0f,
            .color         = color,
        };
    }

    [[nodiscard]] static constexpr auto Plane(
        float       extent        = 10.0f,
        ZHLN::FVec4 color         = {1.0f, 1.0f, 1.0f, 1.0f},
        bool        buildBLAS     = false,
        bool        buildMeshlets = false
    ) noexcept -> PrimitiveRecipe {
        return PrimitiveRecipe {
            .kind          = PrimitiveKind::Plane,
            .buildBLAS     = buildBLAS,
            .buildMeshlets = buildMeshlets,
            .halfExtents   = {0.0f, 0.0f, 0.0f},
            .radius        = extent,
            .height        = 0.0f,
            .color         = color,
        };
    }

    [[nodiscard]] static constexpr auto Sphere(
        float       radius        = 0.5f,
        ZHLN::FVec4 color         = {1.0f, 1.0f, 1.0f, 1.0f},
        bool        buildBLAS     = false,
        bool        buildMeshlets = false
    ) noexcept -> PrimitiveRecipe {
        return PrimitiveRecipe {
            .kind          = PrimitiveKind::Sphere,
            .buildBLAS     = buildBLAS,
            .buildMeshlets = buildMeshlets,
            .halfExtents   = {0.0f, 0.0f, 0.0f},
            .radius        = radius,
            .height        = 0.0f,
            .color         = color,
        };
    }

    [[nodiscard]] static constexpr auto Cylinder(
        float       radius        = 0.5f,
        float       height        = 1.0f,
        ZHLN::FVec4 color         = {1.0f, 1.0f, 1.0f, 1.0f},
        bool        buildBLAS     = false,
        bool        buildMeshlets = false
    ) noexcept -> PrimitiveRecipe {
        return PrimitiveRecipe {
            .kind          = PrimitiveKind::Cylinder,
            .buildBLAS     = buildBLAS,
            .buildMeshlets = buildMeshlets,
            .halfExtents   = {0.0f, 0.0f, 0.0f},
            .radius        = radius,
            .height        = height,
            .color         = color,
        };
    }

    [[nodiscard]] static constexpr auto Cone(
        float       radius        = 0.5f,
        float       height        = 1.0f,
        ZHLN::FVec4 color         = {1.0f, 1.0f, 1.0f, 1.0f},
        bool        buildBLAS     = false,
        bool        buildMeshlets = false
    ) noexcept -> PrimitiveRecipe {
        return PrimitiveRecipe {
            .kind          = PrimitiveKind::Cone,
            .buildBLAS     = buildBLAS,
            .buildMeshlets = buildMeshlets,
            .halfExtents   = {0.0f, 0.0f, 0.0f},
            .radius        = radius,
            .height        = height,
            .color         = color,
        };
    }

    [[nodiscard]] static constexpr auto Tetrahedron(
        ZHLN::FVec4 color         = {1.0f, 1.0f, 1.0f, 1.0f},
        bool        buildBLAS     = false,
        bool        buildMeshlets = false
    ) noexcept -> PrimitiveRecipe {
        return PrimitiveRecipe {
            .kind          = PrimitiveKind::Tetrahedron,
            .buildBLAS     = buildBLAS,
            .buildMeshlets = buildMeshlets,
            .halfExtents   = {0.0f, 0.0f, 0.0f},
            .radius        = 0.0f,
            .height        = 0.0f,
            .color         = color,
        };
    }
};

// Physics role requested for a spawned primitive. None is visual-only.
enum class SpawnBody : uint8_t { None, Static, Dynamic, Kinematic, Sensor };

// Deferred spawn intent. Spawning only attaches this component (plus the
// transform); the assets plugin's resolution system later acquires the
// mesh/material through this cache, creates the requested physics body,
// attaches MeshComponent / PBRComponent, binds the entity in this cache,
// and removes the intent. Until then the entity exists with a valid
// transform but no mesh -- spawning never blocks on GPU or physics work.
struct PrimitiveRecipeComponent {
    PrimitiveRecipe     recipe {};
    MaterialConfig      material = MaterialConfig::Basic();
    SpawnBody           body      = SpawnBody::None;
    DrawFlags           drawFlags = DrawFlags::None;
    // Initial motion for SpawnBody::Dynamic bodies: the body is born
    // moving, so callers never need pending-impulse bookkeeping.
    Physics::DynamicMotion motion {};
};
static_assert(std::is_standard_layout_v<PrimitiveRecipeComponent> && std::is_trivially_copyable_v<PrimitiveRecipeComponent>);

// Backwards-compatible alias for canonical `ZHLN::MeshStreams` defined in
// <Zahlen/COM/GraphicsTypes.hpp>.
namespace SceneCache {
using MeshStreams = ZHLN::MeshStreams;
} // namespace SceneCache

struct CachedMeshInfo {
    CachedMeshID key {};
    MeshBuffers  buffers {};
    float        boundsRadius = 1.0f;
};

struct SceneResourceCacheStats {
    uint32_t liveMeshEntries      = 0;
    uint32_t liveMaterialEntries  = 0;
    uint64_t totalMeshUploads     = 0;
    uint64_t totalMaterialCreates = 0;
    uint64_t totalMeshRefs        = 0;
    uint64_t totalMaterialRefs    = 0;
    uint64_t deviceRecoveries     = 0;
};

static_assert(std::is_standard_layout_v<PrimitiveRecipe> && std::is_trivially_copyable_v<PrimitiveRecipe>);
static_assert(std::is_standard_layout_v<CachedMeshInfo> && std::is_trivially_copyable_v<CachedMeshInfo>);
static_assert(std::is_standard_layout_v<SceneResourceCacheStats> && std::is_trivially_copyable_v<SceneResourceCacheStats>);

struct ISceneResourceCache : COM::IObject {
    // Acquires (or increments refcount on) a cached procedural primitive mesh.
    // Identical canonical recipes share a single GPU upload.
    [[nodiscard]] virtual COM::Result<CachedMeshInfo> AcquirePrimitive(const PrimitiveRecipe& recipe) noexcept = 0;

    // Acquires (or increments refcount on) a caller-keyed stream mesh. Rejects
    // zero/invalid `contentKey` with Error::InvalidArgument (never key caches
    // by pointer addresses). When `retainCpuForRecovery` is true, stream bytes
    // are copied so the cache automatically re-uploads them on device loss.
    [[nodiscard]] virtual COM::Result<CachedMeshInfo> AcquireStreams(
        CachedMeshID contentKey, const COM::ChainInNode* streamDesc, bool retainCpuForRecovery
    ) noexcept = 0;

    // Non-retaining lookup for an already-cached mesh entry.
    [[nodiscard]] virtual COM::Result<CachedMeshInfo> LookupMesh(CachedMeshID key) const noexcept = 0;

    // Explicit reference counting for meshes not solely managed through
    // BindEntity / RebindEntityMesh / BindEntityLODs. When the last reference
    // is released on the matching DeviceGeneration(), the underlying GPU
    // buffers are destroyed.
    virtual bool RetainMesh(CachedMeshID key) noexcept  = 0;
    virtual bool ReleaseMesh(CachedMeshID key) noexcept = 0;

    // Acquires (or increments refcount on) an inline material keyed by the
    // canonical content hash of all chained MaterialDescriptorSlice nodes.
    // Re-registers under the exact same MaterialID after device loss.
    [[nodiscard]] virtual COM::Result<MaterialID> AcquireMaterial(const COM::ChainInNode* materialChain) noexcept = 0;

    virtual bool RetainMaterial(MaterialID id) noexcept  = 0;
    virtual bool ReleaseMaterial(MaterialID id) noexcept = 0;

    // Transfers the caller's already-acquired mesh and/or material leases onto
    // `entity` so despawning `entity` (or ClearScene) releases them
    // automatically and device loss refreshes the entity's buffers. Any
    // previous lease in a non-zero slot is released.
    virtual COM::Result<void> BindEntity(Entity entity, CachedMeshID meshKey, MaterialID materialKey) noexcept = 0;

    // Atomically acquires the cached primitive mesh and material, binds both
    // leases onto `entity` (releasing any prior leases), and attaches
    // MeshComponent + PBRComponent. On any failure, no partial lease or
    // component is left behind.
    virtual COM::Result<void> BindPrimitive(
        Entity entity, const PrimitiveRecipe& recipe, const COM::ChainInNode* materialChain, DrawFlags flags
    ) noexcept = 0;

    // Atomically acquires the caller-keyed stream mesh and material, binds both
    // leases onto `entity` (releasing any prior leases), and attaches
    // MeshComponent + PBRComponent. When `retainCpuForRecovery` is true, stream
    // bytes are kept so device loss re-uploads and refreshes `entity`
    // automatically. On any failure, no partial lease or component is left behind.
    virtual COM::Result<void> BindStreamMesh(
        Entity entity, CachedMeshID contentKey, const COM::ChainInNode* streamDesc, bool retainCpuForRecovery,
        const COM::ChainInNode* materialChain, DrawFlags flags
    ) noexcept = 0;

    // Safely updates an entity's primary cached mesh lease: retains `newKey`
    // (when non-zero), updates the cache's entity binding, releases the
    // previous key, and refreshes MeshComponent::buffers and/or
    // MeshParticleEmitterComponent::buffers if attached.
    virtual COM::Result<void> RebindEntityMesh(Entity entity, CachedMeshID newKey) noexcept = 0;

    // Safely binds up to LODComponent::MAX_LODS cached mesh keys onto `entity`:
    // retains all new keys before releasing any previous LOD keys, patches
    // LODComponent::levels[i].buffers, and syncs MeshComponent::buffers to the
    // active currentLOD level.
    virtual COM::Result<void> BindEntityLODs(Entity entity, COM::Span<const CachedMeshID> lodKeys) noexcept = 0;

    // Idempotent device-generation synchronization. Triggered automatically by
    // the cache's IGraphicsDevice::AddDeviceLostCallback registration; exposed so hosts
    // or tests with explicit recovery ordering can force sync directly.
    virtual COM::Result<void> SyncDevice() noexcept = 0;

    // Drops all cached entries, destroying GPU buffers and unregistering inline
    // materials belonging to the current DeviceGeneration().
    virtual void ClearCache() noexcept = 0;

    [[nodiscard]] virtual SceneResourceCacheStats Stats() const noexcept = 0;

    // --- Typed C++ convenience wrappers (non-virtual) ----------------------

    [[nodiscard]] auto AcquireStreams(
        CachedMeshID contentKey, const MeshStreams& desc, bool retainCpuForRecovery = false
    ) noexcept -> COM::Result<CachedMeshInfo> {
        return AcquireStreams(contentKey, COM::InChain(desc), retainCpuForRecovery);
    }

    template <MaterialDescriptorSlice... Slices>
        requires(sizeof...(Slices) > 0)
    [[nodiscard]] auto AcquireMaterial(const Slices&... slices) noexcept -> COM::Result<MaterialID> {
        return AcquireMaterial(COM::InChain(slices...));
    }

    template <MaterialDescriptorSlice... Slices>
        requires(sizeof...(Slices) > 0)
    [[nodiscard]] auto BindPrimitive(
        Entity entity, const PrimitiveRecipe& recipe, DrawFlags flags, const Slices&... slices
    ) noexcept -> COM::Result<void> {
        return BindPrimitive(entity, recipe, COM::InChain(slices...), flags);
    }

    [[nodiscard]] auto BindPrimitive(
        Entity entity, const PrimitiveRecipe& recipe, const MaterialConfig& material = MaterialConfig::Basic(),
        DrawFlags flags = DrawFlags::None
    ) noexcept -> COM::Result<void> {
        return BindPrimitive(entity, recipe, COM::InChain(material), flags);
    }

    template <MaterialDescriptorSlice... Slices>
        requires(sizeof...(Slices) > 0)
    [[nodiscard]] auto BindStreamMesh(
        Entity entity, CachedMeshID contentKey, const MeshStreams& desc, bool retainCpuForRecovery, DrawFlags flags,
        const Slices&... slices
    ) noexcept -> COM::Result<void> {
        return BindStreamMesh(
            entity, contentKey, COM::InChain(desc), retainCpuForRecovery, COM::InChain(slices...), flags
        );
    }

    [[nodiscard]] auto BindStreamMesh(
        Entity entity, CachedMeshID contentKey, const MeshStreams& desc, bool retainCpuForRecovery = false,
        const MaterialConfig& material = MaterialConfig::Basic(), DrawFlags flags = DrawFlags::None
    ) noexcept -> COM::Result<void> {
        return BindStreamMesh(
            entity, contentKey, COM::InChain(desc), retainCpuForRecovery, COM::InChain(material), flags
        );
    }

  protected:
    ~ISceneResourceCache() = default;
};

static_assert(COM::AuditInterfaceABI<ISceneResourceCache>(), "ISceneResourceCache violates the COM ABI rules.");

} // namespace ZHLN
