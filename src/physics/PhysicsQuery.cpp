// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "PhysicsWorld.hpp"
#include <physics/MathConversions.hpp>
#include <Zahlen/Math/Math3D.hpp>
// clang-format off
#include <Jolt/Jolt.h>
// clang-format on
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/ShapeCast.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/Math/Vec4.hpp>
#include <physics/Physics.hpp>
#include <Jolt/Geometry/AABox.h>
#include <cmath>
#include <optional>
#include <vector>

namespace ZHLN {

namespace {

[[nodiscard]] auto CalculateFrustumAABB(const JPH::Mat44& viewProj) noexcept -> JPH::AABox {
    const JPH::Mat44 invVP = viewProj.Inversed();
    JPH::AABox       bounds;
    for (float z : {0.0f, 1.0f}) {
        for (float y : {-1.0f, 1.0f}) {
            for (float x : {-1.0f, 1.0f}) {
                const JPH::Vec4 worldPos = invVP * JPH::Vec4(x, y, z, 1.0f);
                const float     w        = worldPos.GetW();
                if (std::abs(w) < 1e-6f) {
                    continue;
                }
                bounds.Encapsulate(JPH::Vec3(worldPos.GetX() / w, worldPos.GetY() / w, worldPos.GetZ() / w));
            }
        }
    }
    bounds.ExpandBy(JPH::Vec3::sReplicate(2.0f));
    return bounds;
}

} // namespace


namespace {

[[nodiscard]] constexpr auto IsQueryableBodyState(Physics::SlotState state) noexcept -> bool {
    return state == Physics::SlotState::Alive || state == Physics::SlotState::PendingCreateRigid;
}

auto FindBodyID(const Physics::PhysicsWorld& world, JPH::BodyID bodyID) noexcept -> std::optional<Physics::BodyID> {
    if (bodyID.IsInvalid()) [[unlikely]] {
        return std::nullopt;
    }

    const auto&    bt        = world.bodyTable;
    const uint32_t joltIndex = bodyID.GetIndexAndSequenceNumber() & JPH::BodyID::cMaxBodyIndex;
    if (joltIndex >= bt.joltIndexToBodyID.size()) [[unlikely]] {
        return std::nullopt;
    }

    const uint64_t rawData = bt.joltIndexToBodyID[joltIndex].load(std::memory_order::acquire);
    if (rawData == 0u) {
        return std::nullopt;
    }

    const Physics::BodyID handle = Physics::BodyID::Unpack(rawData);
    if (handle.index >= bt.slotCapacity || bt.generations[handle.index].load(std::memory_order::acquire) != handle.generation) [[unlikely]] {
        return std::nullopt;
    }

    if (IsQueryableBodyState(bt.LoadSlotState(handle.index))) {
        return handle;
    }
    return std::nullopt;
}

class QueryFilter final: public JPH::BodyFilter {
    const Physics::PhysicsWorld& _world;
    JPH::BodyID                  _ignoreID;

  public:
    QueryFilter(const Physics::PhysicsWorld& world, JPH::BodyID ignore): _world(world), _ignoreID(ignore) {
    }
    [[nodiscard]] auto ShouldCollide(const JPH::BodyID& inBodyID) const -> bool override {
        if (inBodyID == _ignoreID) {
            return false;
        }
        const auto handle = FindBodyID(_world, inBodyID);
        if (!handle.has_value()) {
            return false;
        }
        return _world.bodyTable.slotIsSensor[handle->index].load(std::memory_order::acquire) == 0u;
    }
};

} // namespace

auto PhysicsContext::Raycast(ZHLN::DVec3 origin, ZHLN::FVec3 direction, float maxDistance, Physics::BodyID ignore) const -> Physics::RaycastResult {
    const JPH::Vec3 dir   = JPH::Vec3(direction.x, direction.y, direction.z);
    const auto&     world = GetWorld();

    if (world.isStepping.load(std::memory_order::acquire)) {
        return {};
    }

    const float lengthSq = dir.LengthSq();
    if (lengthSq < 1e-6f) {
        return {};
    }

    const JPH::Vec3     scaledDir = dir.Normalized() * maxDistance;
    const JPH::RRayCast ray {JPH::RVec3(origin.x, origin.y, origin.z), scaledDir};
    JPH::RayCastResult  hit;

    const JPH::BodyID ignoreID = Physics::GetBodyID(world, ignore);
    const QueryFilter filter(world, ignoreID);

    const auto* query  = &world.system->GetNarrowPhaseQuery();
    const bool  hasHit = query->CastRay(ray, hit, {}, {}, filter);

    Physics::RaycastResult result {};
    if (hasHit) {
        if (const auto handle = FindBodyID(world, hit.mBodyID)) {
            result.bodyID   = *handle;
            result.hasHit   = true;
            result.fraction = hit.mFraction;
            const auto point = ray.GetPointOnRay(hit.mFraction);
            result.position = {point.GetX(), point.GetY(), point.GetZ()};

            const auto*       lockInterface = &world.system->GetBodyLockInterfaceNoLock();
            JPH::BodyLockRead lock(*lockInterface, hit.mBodyID);
            if (lock.Succeeded()) {
                const auto normal = lock.GetBody().GetWorldSpaceSurfaceNormal(hit.mSubShapeID2, point);
                result.normal = {normal.GetX(), normal.GetY(), normal.GetZ()};
            } else {
                result.normal = {0.0f, 1.0f, 0.0f};
            }
        }
    }
    return result;
}

auto PhysicsContext::RaycastAll(ZHLN::DVec3 origin, ZHLN::FVec3 direction, float maxDistance, Physics::BodyID ignore) const
    -> std::vector<Physics::RaycastResult> {
    std::vector<Physics::RaycastResult> results;
    const JPH::Vec3 dir   = JPH::Vec3(direction.x, direction.y, direction.z);
    const auto&     world = GetWorld();

    if (world.isStepping.load(std::memory_order::acquire)) {
        return results;
    }

    const float lengthSq = dir.LengthSq();
    if (lengthSq < 1e-6f) {
        return results;
    }

    const JPH::Vec3     scaledDir = dir.Normalized() * maxDistance;
    const JPH::RRayCast ray {JPH::RVec3(origin.x, origin.y, origin.z), scaledDir};

    JPH::RayCastSettings settings;
    settings.mBackFaceModeTriangles = JPH::EBackFaceMode::CollideWithBackFaces;
    settings.mBackFaceModeConvex    = JPH::EBackFaceMode::CollideWithBackFaces;
    settings.mTreatConvexAsSolid    = false;

    const JPH::BodyID ignoreID = Physics::GetBodyID(world, ignore);
    const QueryFilter filter(world, ignoreID);

    JPH::AllHitCollisionCollector<JPH::CastRayCollector> collector;
    const auto*                                          query = &world.system->GetNarrowPhaseQuery();
    query->CastRay(ray, settings, collector, {}, {}, filter);

    collector.Sort();

    if (collector.HadHit()) {
        const auto* lockInterface = &world.system->GetBodyLockInterfaceNoLock();

        for (const auto& hit: collector.mHits) {
            Physics::RaycastResult result {};
            if (const auto handle = FindBodyID(world, hit.mBodyID)) {
                result.bodyID   = *handle;
                result.hasHit   = true;
                result.fraction = hit.mFraction;
                const auto point = ray.GetPointOnRay(hit.mFraction);
                result.position = {point.GetX(), point.GetY(), point.GetZ()};

                JPH::BodyLockRead lock(*lockInterface, hit.mBodyID);
                if (lock.Succeeded()) {
                    const auto normal = lock.GetBody().GetWorldSpaceSurfaceNormal(hit.mSubShapeID2, point);
                    result.normal = {normal.GetX(), normal.GetY(), normal.GetZ()};
                } else {
                    result.normal = {0.0f, 1.0f, 0.0f};
                }
                results.push_back(result);
            }
        }
    }
    return results;
}

auto PhysicsContext::RaycastAllPenetrations(
    ZHLN::DVec3 origin, ZHLN::FVec3 direction, float maxDistance, Physics::BodyID ignore
) const -> std::vector<Physics::RaycastPenetrationResult> {
    std::vector<Physics::RaycastPenetrationResult> results;
    const JPH::Vec3 dir   = JPH::Vec3(direction.x, direction.y, direction.z);
    const auto&     world = GetWorld();
    if (world.isStepping.load(std::memory_order::acquire)) {
        return results;
    }

    const float lengthSq = dir.LengthSq();
    if (lengthSq < 1e-6f) {
        return results;
    }

    const JPH::Vec3     dirNorm   = dir.Normalized();
    const JPH::Vec3     scaledDir = dirNorm * maxDistance;
    const JPH::RRayCast ray {JPH::RVec3(origin.x, origin.y, origin.z), scaledDir};

    JPH::RayCastSettings settings;
    settings.mBackFaceModeTriangles = JPH::EBackFaceMode::CollideWithBackFaces;
    settings.mBackFaceModeConvex    = JPH::EBackFaceMode::CollideWithBackFaces;
    settings.mTreatConvexAsSolid    = false;

    const JPH::BodyID ignoreID = Physics::GetBodyID(world, ignore);
    const QueryFilter filter(world, ignoreID);

    JPH::AllHitCollisionCollector<JPH::CastRayCollector> collector;
    const auto*                                          query = &world.system->GetNarrowPhaseQuery();
    query->CastRay(ray, settings, collector, {}, {}, filter);

    collector.Sort();

    if (!collector.HadHit()) {
        return results;
    }

    struct IntermediateHit {
        JPH::BodyID bodyID;
        float       fraction;
        JPH::RVec3  position;
        JPH::Vec3   normal;
        bool        isBackFace;
    };

    const auto* lockInterface = &world.system->GetBodyLockInterfaceNoLock();

    JPH::Array<IntermediateHit> hits;
    hits.reserve(collector.mHits.size());

    for (const auto& hit: collector.mHits) {
        if (FindBodyID(world, hit.mBodyID).has_value()) {
            JPH::BodyLockRead lock(*lockInterface, hit.mBodyID);
            if (lock.Succeeded()) {
                const JPH::RVec3 hitPos     = ray.GetPointOnRay(hit.mFraction);
                const JPH::Vec3  norm       = lock.GetBody().GetWorldSpaceSurfaceNormal(hit.mSubShapeID2, hitPos);
                const bool       isBackFace = (dirNorm.Dot(norm) > 0.0f);
                hits.push_back(IntermediateHit {
                    .bodyID     = hit.mBodyID,
                    .fraction   = hit.mFraction,
                    .position   = hitPos,
                    .normal     = norm,
                    .isBackFace = isBackFace,
                });
            }
        }
    }

    JPH::Array<bool> processed(hits.size(), false);

    for (size_t i = 0; i < hits.size(); ++i) {
        if (processed[i]) {
            continue;
        }

        const auto& entryHit = hits[i];
        const auto  handle   = FindBodyID(world, entryHit.bodyID);
        if (!handle) {
            continue;
        }

        processed[i] = true;

        Physics::RaycastPenetrationResult res {};
        res.hasHit     = true;
        res.bodyID     = *handle;
        res.materialID = Physics::PhysicsMaterialID {world.bodyTable.slotMaterialIDs[handle->index].load(std::memory_order::relaxed)};

        if (!entryHit.isBackFace) {
            res.entryPosition = Physics::FromJoltPosition(entryHit.position);
            res.entryNormal   = Physics::FromJoltVector(entryHit.normal);
            res.entryFraction = entryHit.fraction;

            bool foundExit = false;
            for (size_t j = i + 1; j < hits.size(); ++j) {
                if (!processed[j] && hits[j].bodyID == entryHit.bodyID && hits[j].isBackFace) {
                    processed[j]     = true;
                    res.exitPosition = Physics::FromJoltPosition(hits[j].position);
                    res.exitNormal   = Physics::FromJoltVector(hits[j].normal);
                    res.exitFraction = hits[j].fraction;
                    foundExit        = true;
                    break;
                }
            }

            if (!foundExit) {
                res.exitFraction = 1.0f;
                res.exitPosition = Physics::FromJoltPosition(ray.GetPointOnRay(1.0f));
                res.exitNormal   = Physics::FromJoltVector(-dirNorm);
            }
        } else {
            res.entryPosition = origin;
            res.entryNormal   = Physics::FromJoltVector(-dirNorm);
            res.entryFraction = 0.0f;
            res.exitPosition  = Physics::FromJoltPosition(entryHit.position);
            res.exitNormal    = Physics::FromJoltVector(entryHit.normal);
            res.exitFraction  = entryHit.fraction;
        }

        res.thickness = static_cast<float>((res.exitPosition - res.entryPosition).Length());
        results.push_back(res);
    }
    return results;
}

auto PhysicsContext::RaycastPenetration(ZHLN::DVec3 origin, ZHLN::FVec3 direction, float maxDistance, Physics::BodyID ignore) const
    -> Physics::RaycastPenetrationResult {
    const auto results = RaycastAllPenetrations(origin, direction, maxDistance, ignore);
    if (!results.empty()) {
        return results[0];
    }
    return {};
}

auto PhysicsContext::ShapecastVariant(
    const Physics::ConvexShapeVariant& shape,
    ZHLN::DVec3                        pos,
    ZHLN::Quat                         rot,
    ZHLN::FVec3                        direction,
    float                              maxDistance,
    Physics::BodyID                    ignore
) const -> Physics::ShapeCastResult {
    if (!(maxDistance > 0.0f) || !std::isfinite(maxDistance)) {
        return {};
    }
    const JPH::Vec3 dir   = JPH::Vec3(direction.x, direction.y, direction.z);
    const auto&     world = GetWorld();
    if (world.isStepping.load(std::memory_order::acquire)) {
        return {};
    }

    const float lengthSq = dir.LengthSq();
    if (lengthSq < 1e-6f) {
        return {};
    }

    const JPH::ShapeRefC joltShape = ResolveConvexShape(shape);
    if (joltShape == nullptr) {
        return {};
    }

    const JPH::Vec3       scaledDir = dir.Normalized() * maxDistance;
    const JPH::RShapeCast cast(
        joltShape, JPH::Vec3::sReplicate(1.0f),
        JPH::RMat44::sRotationTranslation(JPH::Quat(rot.x, rot.y, rot.z, rot.w), JPH::RVec3(pos.x, pos.y, pos.z)), scaledDir
    );

    JPH::ClosestHitCollisionCollector<JPH::CastShapeCollector> collector;
    const JPH::BodyID                                          ignoreID = Physics::GetBodyID(world, ignore);
    const QueryFilter                                          filter(world, ignoreID);

    const auto*                  query = &world.system->GetNarrowPhaseQuery();
    const JPH::ShapeCastSettings settings {
        .mBackFaceModeTriangles = JPH::EBackFaceMode::IgnoreBackFaces,
        .mBackFaceModeConvex    = JPH::EBackFaceMode::IgnoreBackFaces,
    };

    query->CastShape(cast, settings, JPH::RVec3::sZero(), collector, {}, {}, filter);

    Physics::ShapeCastResult result {};
    if (collector.HadHit()) {
        if (const auto handle = FindBodyID(world, collector.mHit.mBodyID2)) {
            result.bodyID       = *handle;
            result.hasHit       = true;
            result.fraction     = collector.mHit.mFraction;
            result.contactPoint = Physics::FromJoltPosition(JPH::RVec3(collector.mHit.mContactPointOn2));

            const JPH::Vec3 axis  = -collector.mHit.mPenetrationAxis;
            const float     lenSq = axis.LengthSq();
            result.contactNormal  = Physics::FromJoltVector((lenSq > 1e-6f) ? (axis / std::sqrt(lenSq)) : JPH::Vec3::sAxisY());
        }
    }
    return result;
}

auto PhysicsContext::OverlapVariant(
    const Physics::ConvexShapeVariant& shape,
    ZHLN::DVec3                        pos,
    ZHLN::Quat                         rot
) const -> std::vector<Physics::BodyID> {
    std::vector<Physics::BodyID> results;
    const auto& world = GetWorld();
    if (world.isStepping.load(std::memory_order::acquire)) {
        return results;
    }

    const JPH::ShapeRefC joltShape = ResolveConvexShape(shape);
    if (joltShape == nullptr) {
        return results;
    }

    JPH::AllHitCollisionCollector<JPH::CollideShapeCollector> collector;
    const auto*                                               query = &world.system->GetNarrowPhaseQuery();

    query->CollideShape(
        joltShape, JPH::Vec3::sReplicate(1.0f),
        JPH::RMat44::sRotationTranslation(JPH::Quat(rot.x, rot.y, rot.z, rot.w), JPH::RVec3(pos.x, pos.y, pos.z)),
        {}, JPH::RVec3::sZero(), collector
    );

    for (const auto& hit: collector.mHits) {
        if (const auto handle = FindBodyID(world, hit.mBodyID2)) {
            results.push_back(*handle);
        }
    }
    return results;
}

auto PhysicsContext::OverlapSphere(ZHLN::DVec3 center, float radius) const -> std::vector<Physics::BodyID> {
    return Overlap(Physics::Sphere {.radius = radius}, center);
}

auto PhysicsContext::OverlapAABB(ZHLN::DVec3 minBox, ZHLN::DVec3 maxBox) const -> std::vector<Physics::BodyID> {
    std::vector<Physics::BodyID> results;
    const auto& world = GetWorld();
    if (world.isStepping.load(std::memory_order::acquire)) {
        return results;
    }

    const JPH::AABox                                              box {JPH::RVec3(minBox.x, minBox.y, minBox.z), JPH::RVec3(maxBox.x, maxBox.y, maxBox.z)};
    JPH::AllHitCollisionCollector<JPH::CollideShapeBodyCollector> collector;
    const auto*                                                   query = &world.system->GetBroadPhaseQuery();

    query->CollideAABox(box, collector);

    for (const auto& hitID: collector.mHits) {
        if (const auto handle = FindBodyID(world, hitID)) {
            results.push_back(*handle);
        }
    }
    return results;
}

auto PhysicsContext::QueryAABB(ZHLN::DVec3 min, ZHLN::DVec3 max) const -> std::vector<Physics::BodyID> {
    std::vector<Physics::BodyID> results;
    const auto& world = GetWorld();
    if (world.isStepping.load(std::memory_order::acquire)) {
        return results;
    }

    const JPH::AABox box {JPH::RVec3(min.x, min.y, min.z), JPH::RVec3(max.x, max.y, max.z)};

    struct SimpleCollector final: public JPH::CollideShapeBodyCollector {
        const Physics::PhysicsWorld&     worldRef;
        std::vector<Physics::BodyID>& out;

        SimpleCollector(const Physics::PhysicsWorld& w, std::vector<Physics::BodyID>& o): worldRef(w), out(o) {
        }

        void AddHit(const JPH::BodyID& inBodyID) override {
            if (const auto handle = FindBodyID(worldRef, inBodyID)) {
                out.push_back(*handle);
            }
        }
    };

    SimpleCollector collector(world, results);
    world.system->GetBroadPhaseQuery().CollideAABox(box, collector);
    return results;
}

auto PhysicsContext::FrustumCull(const JPH::Mat44& viewProj, const Frustum& frustum) const -> std::vector<Physics::BodyID> {
    std::vector<Physics::BodyID> results;
    const auto& world = GetWorld();
    if (world.isStepping.load(std::memory_order::acquire)) {
        return results;
    }

    const JPH::AABox frustumAABB = CalculateFrustumAABB(viewProj);

    struct CullCollector final: public JPH::CollideShapeBodyCollector {
        const Physics::PhysicsWorld&     worldRef;
        const Frustum&                   frustumRef;
        std::vector<Physics::BodyID>& out;

        CullCollector(const Physics::PhysicsWorld& w, const Frustum& f, std::vector<Physics::BodyID>& o): worldRef(w), frustumRef(f), out(o) {
        }

        void AddHit(const JPH::BodyID& inBodyID) override {
            if (const auto handle = FindBodyID(worldRef, inBodyID)) {
                JPH::BodyLockRead lock(worldRef.system->GetBodyLockInterfaceNoLock(), inBodyID);
                if (lock.Succeeded()) {
                    const JPH::AABox bounds = lock.GetBody().GetWorldSpaceBounds();
                    const JPH::Vec3  center = bounds.GetCenter();
                    const float      radius = bounds.GetExtent().Length();

                    if (frustumRef.IsSphereVisible({center.GetX(), center.GetY(), center.GetZ()}, radius)) {
                        out.push_back(*handle);
                    }
                }
            }
        }
    };

    CullCollector collector(world, frustum, results);
    world.system->GetBroadPhaseQuery().CollideAABox(frustumAABB, collector);
    return results;
}

} // namespace ZHLN
