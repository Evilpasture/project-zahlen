// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// clang-format off
#include <Jolt/Jolt.h>
// clang-format on
#include <Jolt/Core/Array.h>
#include <Jolt/Physics/Collision/Shape/Shape.h>
#include <Threading/Mutex.hpp>
#include <Zahlen/Core/Hash.hpp>
#include <Physics/Physics.hpp>
#include <cstdint>
#include <span>
#include <type_traits>
#include <unordered_map>
#include <vector>

namespace ZHLN::Physics {

// Internal cache-key tags for the primitive flyweights. This is not a
// creation API: creation spells shapes as their value structs (Box, Sphere,
// ...) and hands them to a typed Resolve; the tag only keys the map.
enum class CachedShape : uint32_t { Box = 0, Sphere = 1, Capsule = 2, Cylinder = 3, Plane = 4 };

struct ShapeKey {
    uint32_t type = 0;
    float    p1   = 0.0f;
    float    p2   = 0.0f;
    float    p3   = 0.0f;
    float    p4   = 0.0f;

    [[nodiscard]] constexpr auto operator==(const ShapeKey&) const noexcept -> bool = default;
};

struct ShapeEntry {
    ShapeKey       key {};
    JPH::ShapeRefC shape;
};

struct MeshKey {
    uint64_t vertexHash, indexHash;
    uint32_t vertexCount, indexCount;
    [[nodiscard]] auto operator==(const MeshKey&) const noexcept -> bool = default;
};
struct MeshKeyHash {
    [[nodiscard]] auto operator()(const MeshKey& key) const noexcept -> size_t {
        auto h = static_cast<size_t>(key.vertexHash);
        ZHLN::HashCombine(h, static_cast<size_t>(key.indexHash), key.vertexCount, key.indexCount);
        return h;
    }
};

struct MeshShapeSlot {
    uint32_t       generation = 1;
    JPH::ShapeRefC shape      {};
};

// Jolt shapes are immutable and reference counted; lookups and insertions
// take this mutex, but simulation steps do not.
class alignas(64) ShapeCache {
  public:
    // One typed overload per shape: no runtime type enum crosses into the
    // cache API, so a wrong-shape/wrong-argument pairing cannot compile.
    [[nodiscard]] auto Resolve(const Box& shape) -> JPH::ShapeRefC;
    [[nodiscard]] auto Resolve(const Sphere& shape) -> JPH::ShapeRefC;
    [[nodiscard]] auto Resolve(const Capsule& shape) -> JPH::ShapeRefC;
    [[nodiscard]] auto Resolve(const Cylinder& shape) -> JPH::ShapeRefC;
    [[nodiscard]] auto Resolve(const Plane& shape) -> JPH::ShapeRefC;
    [[nodiscard]] auto Resolve(const TriangleMesh& shape) -> JPH::ShapeRefC;
    [[nodiscard]] auto Resolve(CollisionShapeID id) -> JPH::ShapeRefC;
    [[nodiscard]] auto Resolve(const HeightField& shape) -> JPH::ShapeRefC;
    [[nodiscard]] auto Resolve(const Compound& shape) -> JPH::ShapeRefC;

    [[nodiscard]] auto CreateTriangleMeshShape(
        std::span<const FVec3> vertices, std::span<const uint32_t> indices
    ) noexcept -> CollisionShapeID;
    void               DestroyTriangleMeshShape(CollisionShapeID id) noexcept;
    [[nodiscard]] auto HasTriangleMeshShape(CollisionShapeID id) const noexcept -> bool;
    void               ClearMeshes() noexcept;
    void               Clear() noexcept;

  private:
    [[nodiscard]] auto GetOrCreate(CachedShape type, float p1, float p2, float p3, float p4) -> JPH::ShapeRefC;

    mutable ZHLN::Mutex                                      mutex {};
    JPH::Array<ShapeEntry>                                   entries;
    std::unordered_map<MeshKey, JPH::ShapeRefC, MeshKeyHash> meshes;
    std::vector<MeshShapeSlot>                               meshShapeSlots;
    std::vector<uint32_t>                                    freeMeshShapeSlots;
};

static_assert(std::is_standard_layout_v<ShapeKey>);

} // namespace ZHLN::Physics
