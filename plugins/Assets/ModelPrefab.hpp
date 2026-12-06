// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Zahlen/Asset/AssetID.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/Core/String.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/Math/Vec4.hpp>
#include <Zahlen/Physics/PhysicsShapes.hpp>
#include <Zahlen/Render/AssetDefaults.hpp>
#include <Zahlen/Render/RenderIDs.hpp>
#include <Zahlen/Render/SkeletalAnimation.hpp>
#include <Zahlen/Render/Types.hpp>
#include <algorithm>
#include <cstdint>
#include <limits>
#include <numbers>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace ZHLN::Assets {

inline constexpr uint32_t kInvalidPrimitive = std::numeric_limits<uint32_t>::max();

struct ModelNode {
    String64 name;
    int32_t  parentIndex    = -1;
    Mat4x4   localTransform = Mat4x4::Identity();
    bool     hasMesh        = false;
};

// Prefab-owned compound collider storage. Runtime triangle-mesh shapes are
// referenced directly by Physics::CollisionShapeID; zero CPU vertex/index
// copies are retained in prefabs or physics.
struct OwnedCompound {
    std::vector<Physics::CompoundChild> children;

    [[nodiscard]] auto View(std::vector<COM::ChainInNode>& scratch) const -> Physics::Compound {
        return Physics::StampCompoundNodes(children, scratch);
    }
};

using ModelCollider = std::variant<
    std::monostate, Physics::Box, Physics::Sphere, Physics::Capsule, Physics::Cylinder, Physics::Plane,
    Physics::HeightField, Physics::CollisionShapeID, OwnedCompound>;

[[nodiscard]] inline auto MakePrefabBoxCollider(FVec3 halfExtents, FVec3 center = {}) -> ModelCollider {
    if (center == FVec3 {}) return Physics::Box {halfExtents};
    OwnedCompound compound;
    compound.children.push_back(Physics::Placed<Physics::Box> {Physics::Box {halfExtents}, center});
    return compound;
}

inline void AppendPrefabCollider(OwnedCompound& compound, const ModelCollider& source) {
    std::visit(
        [&](const auto& shape) {
            using S = std::remove_cvref_t<decltype(shape)>;
            if constexpr (std::is_same_v<S, OwnedCompound>) {
                compound.children.insert(compound.children.end(), shape.children.begin(), shape.children.end());
            } else if constexpr (std::is_same_v<S, Physics::CollisionShapeID>) {
                compound.children.push_back(Physics::Placed<Physics::CollisionShapeID> {shape, {}});
            } else if constexpr (std::is_same_v<S, Physics::Box>) {
                compound.children.push_back(Physics::Placed<Physics::Box> {shape});
            } else if constexpr (std::is_same_v<S, Physics::Sphere>) {
                compound.children.push_back(Physics::Placed<Physics::Sphere> {shape});
            } else if constexpr (std::is_same_v<S, Physics::Capsule>) {
                compound.children.push_back(Physics::Placed<Physics::Capsule> {shape});
            } else if constexpr (std::is_same_v<S, Physics::Cylinder>) {
                compound.children.push_back(Physics::Placed<Physics::Cylinder> {shape});
            } else if constexpr (std::is_same_v<S, Physics::Plane>) {
                compound.children.push_back(Physics::Placed<Physics::Plane> {shape});
            }
        },
        source
    );
}

// Unique GPU primitive shared across zero or more ModelParts inside one prefab.
struct PrefabPrimitive {
    MeshBuffers mesh {};
    uint32_t    morphOffset      = 0;
    uint32_t    activeMorphCount = 0;

    [[nodiscard]] auto MorphDeltaCount() const noexcept -> uint32_t {
        return mesh.Valid() ? activeMorphCount * mesh.vertexCount : 0u;
    }
};

struct MorphDeltaRange {
    uint32_t offset    = 0;
    uint32_t vec4Count = 0;

    auto operator==(const MorphDeltaRange&) const noexcept -> bool = default;
};

// Move-only RAII owner for a prefab's deduplicated GPU handles. Releases
// handles on destruction or replacement only when the engine is still on the
// matching device generation (preventing ABA hazards after device loss).
struct PrefabGPUOwnership {
    COM::IEngine*                engine           = nullptr;
    uint64_t                     deviceGeneration = 0;
    bool                         ready            = false;
    std::vector<BufferID>        buffers;
    std::vector<MorphDeltaRange> morphRanges;
    std::vector<MaterialID>      materials;

    PrefabGPUOwnership() = default;
    ~PrefabGPUOwnership() noexcept { Release(); }

    PrefabGPUOwnership(const PrefabGPUOwnership&)            = delete;
    PrefabGPUOwnership& operator=(const PrefabGPUOwnership&) = delete;

    PrefabGPUOwnership(PrefabGPUOwnership&& other) noexcept
        : engine(std::exchange(other.engine, nullptr))
        , deviceGeneration(std::exchange(other.deviceGeneration, 0))
        , ready(std::exchange(other.ready, false))
        , buffers(std::move(other.buffers))
        , morphRanges(std::move(other.morphRanges))
        , materials(std::move(other.materials)) {
    }

    auto operator=(PrefabGPUOwnership&& other) noexcept -> PrefabGPUOwnership& {
        if (this != &other) {
            Release();
            engine           = std::exchange(other.engine, nullptr);
            deviceGeneration = std::exchange(other.deviceGeneration, 0);
            ready            = std::exchange(other.ready, false);
            buffers          = std::move(other.buffers);
            morphRanges      = std::move(other.morphRanges);
            materials        = std::move(other.materials);
        }
        return *this;
    }

    [[nodiscard]] auto IsLive() const noexcept -> bool {
        return ready && engine != nullptr && engine->DeviceGeneration() == deviceGeneration;
    }

    void Release(std::span<const uint32_t> keepMorphOffsets = {}) noexcept {
        if (IsLive()) {
            if (COM::IGraphicsDevice* graphics = engine->Graphics(); graphics != nullptr) {
                for (const MaterialID mat: materials) {
                    graphics->UnregisterMaterial(mat);
                }
                for (const BufferID buffer: buffers) {
                    graphics->DestroyBuffer(buffer);
                }
                for (const MorphDeltaRange& range: morphRanges) {
                    if (std::find(keepMorphOffsets.begin(), keepMorphOffsets.end(), range.offset) ==
                        keepMorphOffsets.end()) {
                        graphics->FreeMorphDeltas(range.offset, range.vec4Count);
                    }
                }
            }
        }
        engine           = nullptr;
        deviceGeneration = 0;
        ready            = false;
        buffers.clear();
        morphRanges.clear();
        materials.clear();
    }
};

// Lightweight spawn-time traits inspected from IGraphicsDevice::InspectMaterial.
// No parallel renderer Material struct is duplicated inside the asset cache.
struct CachedMaterialTraits {
    bool  hasMaterial    = false;
    bool  unlit          = false;
    bool  forwardOnly    = false; // AlphaMode::Blend or (!unlit && transmissionFactor > 0)
    FVec3 emissiveFactor {0.0f, 0.0f, 0.0f};
};

struct ModelPart {
    String64             name;
    AssetID              meshAsset {};
    MaterialID           materialAsset {};
    uint32_t             primitiveIndex = kInvalidPrimitive;
    MeshBuffers          mesh {};
    CachedMaterialTraits materialTraits {};

    Mat4x4 localTransform = Mat4x4::Identity();

    uint32_t jointOffset   = 0;
    bool     isSkinned     = false;
    int32_t  nodeIndex     = -1;
    int32_t  skeletonIndex = -1;

    uint32_t morphOffset         = 0;
    uint32_t activeMorphCount    = 0;
    FVec4    defaultMorphWeights = {0.0f, 0.0f, 0.0f, 0.0f};

    float boundingRadius = 1.0f;
    FVec3 localMin       = {0.0f, 0.0f, 0.0f};
    FVec3 localMax       = {0.0f, 0.0f, 0.0f};

    ModelCollider meshCollider {};
    ModelCollider boxCollider {};

    DrawFlags drawFlags = DrawFlags::None;

    std::vector<CSGModifier> csgModifiers;
};

struct ModelLight {
    String64  name;
    int32_t   nodeIndex = -1;
    LightType type      = LightType::Point;
    FVec3     color {1.0f, 1.0f, 1.0f};
    float     intensity      = 1.0f;
    float     range          = 0.0f;
    float     innerConeAngle = 0.0f;
    float     outerConeAngle = std::numbers::pi_v<float> * 0.25f;
};

struct ModelPrefab {
    String256 virtualPath;

    float    emissiveFactorScale = kGLTFEmissiveDisplayScale;
    uint32_t maxTextureDimension = kGLTFDefaultMaxTextureDimension;
    uint64_t gpuRevision         = 0;

    // Primitive-centric unique GPU resource ownership, released automatically
    // by ~PrefabGPUOwnership() when this prefab is destroyed or replaced.
    std::vector<PrefabPrimitive> primitives;
    PrefabGPUOwnership           gpu {};

    std::vector<ModelPart>     parts;
    std::vector<ModelNode>     nodes;
    std::vector<Skeleton>      skeletons;
    std::vector<AnimationClip> animations;
    std::vector<ModelLight>    lights;

    ModelPrefab()  = default;
    ~ModelPrefab() = default;

    ModelPrefab(const ModelPrefab&)            = delete;
    ModelPrefab& operator=(const ModelPrefab&) = delete;
    ModelPrefab(ModelPrefab&&)                 = default;
    ModelPrefab& operator=(ModelPrefab&&)      = default;

    // Builds deduplicated primitive, buffer, morph-range, and registered
    // material ownership from `parts` once (on commit or replacement). Callers
    // transferring replacement handles must move out the prior `gpu` first if
    // morph offsets are preserved across the swap.
    void RebuildPrimitiveOwnership(COM::IEngine& ownerEngine, uint64_t generation) {
        primitives.clear();
        PrefabGPUOwnership next {};
        next.engine           = &ownerEngine;
        next.deviceGeneration = generation;
        next.ready            = true;

        auto pushUniqueBuffer = [&](BufferID id) {
            if (id != BufferID {} && std::find(next.buffers.begin(), next.buffers.end(), id) == next.buffers.end()) {
                next.buffers.push_back(id);
            }
        };
        auto pushUniqueMorph = [&](uint32_t offset, uint32_t vec4Count) {
            if (vec4Count == 0) return;
            const MorphDeltaRange range {.offset = offset, .vec4Count = vec4Count};
            if (std::find(next.morphRanges.begin(), next.morphRanges.end(), range) == next.morphRanges.end()) {
                next.morphRanges.push_back(range);
            }
        };
        auto pushUniqueMaterial = [&](MaterialID id) {
            if (id != MaterialID {} && std::find(next.materials.begin(), next.materials.end(), id) == next.materials.end()) {
                next.materials.push_back(id);
            }
        };

        for (auto& part: parts) {
            if (part.mesh != MeshBuffers {}) {
                uint32_t foundIndex = kInvalidPrimitive;
                for (uint32_t idx = 0; idx < primitives.size(); ++idx) {
                    const auto& prim = primitives[idx];
                    if (prim.mesh == part.mesh && prim.morphOffset == part.morphOffset &&
                        prim.activeMorphCount == part.activeMorphCount) {
                        foundIndex = idx;
                        break;
                    }
                }
                if (foundIndex == kInvalidPrimitive) {
                    foundIndex = static_cast<uint32_t>(primitives.size());
                    primitives.push_back(PrefabPrimitive {
                        .mesh             = part.mesh,
                        .morphOffset      = part.morphOffset,
                        .activeMorphCount = part.activeMorphCount,
                    });
                }
                part.primitiveIndex = foundIndex;
                for (const BufferID buf: {part.mesh.positions, part.mesh.tangentFrames, part.mesh.surfaces, part.mesh.skin,
                                          part.mesh.indices, part.mesh.meshlets, part.mesh.meshletVertices, part.mesh.meshletTriangles}) {
                    pushUniqueBuffer(buf);
                }
                if (part.mesh.Valid() && part.activeMorphCount > 0) {
                    pushUniqueMorph(part.morphOffset, part.activeMorphCount * part.mesh.vertexCount);
                }
            } else {
                part.primitiveIndex = kInvalidPrimitive;
            }
            if (part.materialTraits.hasMaterial) {
                pushUniqueMaterial(part.materialAsset);
            }
        }

        gpu = std::move(next);
    }
};

} // namespace ZHLN::Assets
