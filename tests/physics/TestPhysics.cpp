// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "TestsFramework.hpp"
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/ILogicWorld.hpp>
#include <Zahlen/COM/ISimulation.hpp>
#include <Zahlen/COM/LogicWorldFactory.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/Math/Angles.hpp>
#include <Zahlen/Math/Quat.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/Physics/PhysicsShapes.hpp>
#include <Zahlen/Physics/PhysicsValues.hpp>
#include <Zahlen/Threading/TaskSystem.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <expected>
#include <numbers>
#include <vector>

namespace {

using ZHLN::DVec3;
using ZHLN::FVec3;

// Compile-time modifier gating & FixedCompound lifetime checks.
static_assert([]<typename B = ZHLN::Physics::Box> {
    return !requires { ZHLN::Physics::MakeCompound(ZHLN::Physics::Placed {B {}}).MakeNodes(); };
}(), "FixedCompound::MakeNodes() must reject rvalues so spans never dangle.");

static_assert([]<typename Sim = ZHLN::COM::ISimulation> {
    return requires(Sim& s, ZHLN::Physics::PhysicsMaterialID mat) {
        s.CreateStaticBody(ZHLN::Physics::Box {}, ZHLN::Physics::Pose {}, mat, ZHLN::Physics::MovingBroadphase {});
        s.CreateStaticBody(ZHLN::Physics::Box {}, ZHLN::Physics::Sensor {});
        s.CreateDynamicBody(ZHLN::Physics::Box {}, ZHLN::Physics::Pose {}, ZHLN::Physics::DynamicMotion {}, mat, ZHLN::Physics::Sensor {});
        s.CreateKinematicBody(ZHLN::Physics::Box {}, ZHLN::Physics::Pose {}, mat, ZHLN::Physics::Sensor {});
        s.CreateCharacter(ZHLN::Physics::Capsule {}, ZHLN::Physics::CharacterBody {}, ZHLN::Physics::CollisionFilter {});
        s.CreateCharacter(ZHLN::Physics::Capsule {}, ZHLN::Physics::Pose {}, ZHLN::Physics::CollisionFilter {});
    };
}());

static_assert([]<typename Sim = ZHLN::COM::ISimulation> {
    return !requires(Sim& s) {
        s.CreateCharacter(ZHLN::Physics::Capsule {}, ZHLN::Physics::CharacterBody {}, ZHLN::Physics::Sensor {});
    };
}());

static_assert([]<typename Sim = ZHLN::COM::ISimulation> {
    return !requires(Sim& s, ZHLN::Physics::SurfaceMaterial surf, ZHLN::Physics::PhysicsMaterialID mat) {
        s.CreateDynamicBody(ZHLN::Physics::Box {}, surf, mat);
    };
}());
static_assert([]<typename Sim = ZHLN::COM::ISimulation> {
    return !requires(Sim& s) {
        s.CreateDynamicBody(ZHLN::Physics::Box {}, ZHLN::Physics::MovingBroadphase {});
    };
}());
static_assert([]<typename Sim = ZHLN::COM::ISimulation> {
    return !requires(Sim& s) {
        s.CreateKinematicBody(ZHLN::Physics::Box {}, ZHLN::Physics::MovingBroadphase {});
    };
}());
static_assert([]<typename Sim = ZHLN::COM::ISimulation> {
    return !requires(Sim& s, ZHLN::Physics::SurfaceMaterial surf) {
        s.CreateCharacter(ZHLN::Physics::Capsule {}, ZHLN::Physics::CharacterBody {}, surf);
    };
}());
static_assert([]<typename Sim = ZHLN::COM::ISimulation> {
    return !requires(Sim& s, ZHLN::Physics::PhysicsMaterialID mat) {
        s.CreateCharacter(ZHLN::Physics::Capsule {}, ZHLN::Physics::CharacterBody {}, mat);
    };
}());
static_assert([]<typename Sim = ZHLN::COM::ISimulation> {
    return !requires(Sim& s) {
        s.CreateCharacter(ZHLN::Physics::Capsule {}, ZHLN::Physics::Pose {}, ZHLN::Physics::CharacterBody {});
    };
}());

[[nodiscard]] auto MakePhysicsWorld() -> ZHLN::COM::Ref<ZHLN::COM::ILogicWorld> {
    auto res = ZHLN::COM::CreateLogicWorld();
    ZHLN::Test::ExpectTrue(res.has_value());
    return std::move(*res);
}

struct PhysicsTestSuite {
    ZHLN::TaskSystem::Scope taskScope {2, 32};

    struct Tests {
        std::expected<void, ZHLN::Test::TestFailure> dynamic_body_falls_and_settles_on_static_floor() {
            auto  world = MakePhysicsWorld();
            auto& sim   = *world->Simulation();

            const auto floor = sim.CreateStaticBody(
                ZHLN::Physics::Box {.halfExtents = {20.0f, 0.5f, 20.0f}},
                ZHLN::Physics::Pose {.position = DVec3 {0.0, -0.5, 0.0}}
            );
            const auto box = sim.CreateDynamicBody(
                ZHLN::Physics::Box {.halfExtents = {0.5f, 0.5f, 0.5f}},
                ZHLN::Physics::Pose {.position = DVec3 {0.0, 4.0, 0.0}}
            );
            ZHLN::Test::ExpectTrue(floor.HasValue() && box.HasValue());
            ZHLN::Test::ExpectFalse(sim.IsBodyDynamic(floor.Value()));
            ZHLN::Test::ExpectTrue(sim.IsBodyDynamic(box.Value()));

            for (int i = 0; i < 180; ++i) {
                sim.Step(1.0f / 60.0f);
            }

            const auto pos = sim.BodyPosition(box.Value());
            ZHLN::Test::ExpectTrue(pos.HasValue());
            ZHLN::Test::ExpectTrue(pos.Value().y > 0.40 && pos.Value().y < 0.65);

            const auto state = sim.BodyState(box.Value());
            ZHLN::Test::ExpectTrue(state.HasValue());
            ZHLN::Test::ExpectTrue(std::abs(static_cast<double>(state.Value().currentPosition.y) - pos.Value().y) < 1e-4);
            return {};
        }

        std::expected<void, ZHLN::Test::TestFailure> impulses_linear_velocity_and_kinematic_pose() {
            auto  world = MakePhysicsWorld();
            auto& sim   = *world->Simulation();

            const auto sphere = sim.CreateDynamicBody(
                ZHLN::Physics::Sphere {0.5f}, ZHLN::Physics::Pose {.position = DVec3 {0.0, 10.0, 0.0}}
            );
            ZHLN::Test::ExpectTrue(sphere.HasValue());
            sim.SetVelocity(sphere.Value(), FVec3 {6.0f, 0.0f, 0.0f});
            sim.Step(1.0f / 60.0f);
            const auto vel = sim.BodyLinearVelocity(sphere.Value());
            ZHLN::Test::ExpectTrue(vel.HasValue() && std::abs(vel.Value().x - 6.0f) < 0.1f);
            const auto moved = sim.BodyPosition(sphere.Value());
            ZHLN::Test::ExpectTrue(moved.HasValue() && moved.Value().x > 0.05);

            sim.AddImpulse(sphere.Value(), FVec3 {0.0f, 0.0f, 20.0f});
            sim.Step(1.0f / 60.0f);
            const auto afterImpulse = sim.BodyLinearVelocity(sphere.Value());
            ZHLN::Test::ExpectTrue(afterImpulse.HasValue() && afterImpulse.Value().z > 0.0f);

            const auto kinematic = sim.CreateKinematicBody(
                ZHLN::Physics::Box {.halfExtents = {1.0f, 1.0f, 1.0f}},
                ZHLN::Physics::Pose {.position = DVec3 {0.0, 0.0, 0.0}}
            );
            ZHLN::Test::ExpectTrue(kinematic.HasValue());
            const ZHLN::Quat targetRot = ZHLN::Quat::FromAxisAngle(FVec3 {0.0f, 1.0f, 0.0f}, ZHLN::RadF {std::numbers::pi_v<float> * 0.5f});
            sim.SetPose(kinematic.Value(), DVec3 {3.0, 5.0, -2.0}, targetRot);
            sim.Step(1.0f / 60.0f);
            const auto kinState = sim.BodyState(kinematic.Value());
            ZHLN::Test::ExpectTrue(kinState.HasValue() && std::abs(kinState.Value().currentPosition.x - 3.0f) < 0.1f);
            if (kinState.HasValue()) {
                const ZHLN::Quat actualRot {kinState.Value().currentRotation};
                const float      alignment = std::abs(actualRot.x * targetRot.x + actualRot.y * targetRot.y +
                                                      actualRot.z * targetRot.z + actualRot.w * targetRot.w);
                ZHLN::Test::ExpectTrue(alignment > 0.999f);
            }
            return {};
        }

        std::expected<void, ZHLN::Test::TestFailure> raycast_sphere_query_and_batch_destroy() {
            auto  world = MakePhysicsWorld();
            auto& sim   = *world->Simulation();

            const auto target = sim.CreateStaticBody(
                ZHLN::Physics::Box {.halfExtents = {1.0f, 1.0f, 1.0f}},
                ZHLN::Physics::Pose {.position = DVec3 {0.0, 0.0, 5.0}}
            );
            ZHLN::Test::ExpectTrue(target.HasValue());

            const auto hit = sim.Raycast(DVec3 {0.0, 0.0, 0.0}, FVec3 {0.0f, 0.0f, 1.0f}, 20.0f, ZHLN::Physics::BodyID {});
            ZHLN::Test::ExpectTrue(hit.hasHit);
            ZHLN::Test::ExpectEq(hit.bodyID, target.Value());
            ZHLN::Test::ExpectTrue(std::abs(hit.position.z - 4.0) < 0.05);

            // Ignoring the target body misses cleanly.
            const auto ignored = sim.Raycast(DVec3 {0.0, 0.0, 0.0}, FVec3 {0.0f, 0.0f, 1.0f}, 20.0f, target.Value());
            ZHLN::Test::ExpectFalse(ignored.hasHit);

            const auto nearby = sim.BodiesInSphere(DVec3 {0.0, 0.0, 5.0}, 2.5f);
            ZHLN::Test::ExpectEq(nearby.size(), size_t {1});

            const std::array<ZHLN::Physics::BodyID, 1> toDestroy {ZHLN::Physics::BodyID(target.Value())};
            sim.DestroyBodies(ZHLN::COM::Span<const ZHLN::Physics::BodyID>(toDestroy.data(), toDestroy.size()));
            ZHLN::Test::ExpectFalse(sim.BodyPosition(target.Value()).HasValue());
            return {};
        }

        std::expected<void, ZHLN::Test::TestFailure> dual_shape_character_creation_grounding_and_teleport() {
            auto  world = MakePhysicsWorld();
            auto& sim   = *world->Simulation();

            const auto floor = sim.CreateStaticBody(
                ZHLN::Physics::Box {.halfExtents = {20.0f, 0.5f, 20.0f}},
                ZHLN::Physics::Pose {.position = DVec3 {0.0, -0.5, 0.0}}
            );
            ZHLN::Test::ExpectTrue(floor.HasValue());

            // Placed CTAD deduces Placed<Sphere> and Placed<Capsule> cleanly.
            const auto hull = ZHLN::Physics::MakeCompound(
                ZHLN::Physics::Placed {ZHLN::Physics::Sphere {0.40F}, {0.0F, 0.40F, 0.0F}},
                ZHLN::Physics::Placed {ZHLN::Physics::Capsule {0.20F, 0.50F}, {0.0F, 0.82F, 0.0F}});
            const auto character = sim.CreateCharacter(
                hull,
                ZHLN::Physics::CharacterBody {
                    .position         = DVec3 {0.0, 0.15, 0.0},
                    .supportingVolume = ZHLN::Physics::Plane {{0.0f, 1.0f, 0.0f}, -0.40F},
                });
            ZHLN::Test::ExpectTrue(character.HasValue());
            ZHLN::Test::ExpectTrue(sim.CharacterGroundOffset(character.Value()) >= 0.0f);

            sim.SetVelocity(character.Value(), FVec3 {2.0f, -4.0f, 0.0f});
            for (int i = 0; i < 30; ++i) {
                sim.Step(1.0f / 60.0f);
            }
            ZHLN::Test::ExpectTrue(sim.IsCharacterOnGround(character.Value()));
            const auto pos = sim.BodyPosition(character.Value());
            ZHLN::Test::ExpectTrue(pos.HasValue() && pos.Value().x > 0.5);

            sim.SetPose(character.Value(), DVec3 {-4.0, 2.0, 3.0});
            sim.SetVelocity(character.Value(), FVec3 {0.0f, 0.0f, 0.0f});
            sim.Step(1.0f / 60.0f);
            const auto teleported = sim.BodyPosition(character.Value());
            ZHLN::Test::ExpectTrue(teleported.HasValue() && std::abs(teleported.Value().x - (-4.0)) < 1e-3);

            const auto capsuleChar = sim.CreateCharacter(
                ZHLN::Physics::Capsule {.halfHeight = 0.6f, .radius = 0.3f},
                ZHLN::Physics::Pose {.position = DVec3 {2.0, 1.5, 0.0}}
            );
            ZHLN::Test::ExpectTrue(capsuleChar.HasValue() && capsuleChar.Value() != ZHLN::Physics::CharacterID {});
            return {};
        }

        std::expected<void, ZHLN::Test::TestFailure> mesh_shape_and_material_registration() {
            auto  world = MakePhysicsWorld();
            auto& sim   = *world->Simulation();

            // Jolt's default (0.2, 0.0) resolves straight to PhysicsMaterialID::Default (0)
            // without consuming a new material table slot.
            const auto defaultMat = sim.RegisterMaterial(ZHLN::Physics::SurfaceMaterial {.friction = 0.2f, .restitution = 0.0f});
            ZHLN::Test::ExpectEq(static_cast<uint32_t>(defaultMat), static_cast<uint32_t>(ZHLN::Physics::PhysicsMaterialID::Default));
            ZHLN::Test::ExpectEq(static_cast<uint32_t>(defaultMat), 0u);

            const auto materialID = sim.RegisterMaterial(ZHLN::Physics::SurfaceMaterial {.friction = 0.8f, .restitution = 0.2f});
            ZHLN::Test::ExpectEq(static_cast<uint32_t>(materialID), 1u);
            // The same fingerprint reuses the handle.
            const auto again = sim.RegisterMaterial(ZHLN::Physics::SurfaceMaterial {.friction = 0.8f, .restitution = 0.2f});
            ZHLN::Test::ExpectEq(static_cast<uint32_t>(again), static_cast<uint32_t>(materialID));

            // Pre-registered PhysicsMaterialID works directly on Static, Kinematic, and Dynamic bodies.
            const auto matStatic = sim.CreateStaticBody(
                ZHLN::Physics::Box {{1.0f, 0.5f, 1.0f}}, ZHLN::Physics::Pose {.position = {0.0, -2.0, 0.0}}, materialID);
            const auto matDynamic = sim.CreateDynamicBody(
                ZHLN::Physics::Sphere {0.4f}, ZHLN::Physics::Pose {.position = {0.0, 6.0, 0.0}}, materialID);
            ZHLN::Test::ExpectTrue(matStatic.HasValue() && matDynamic.HasValue());

            const ZHLN::FVec3 v[] = {{-5.0f, 0.0f, -5.0f}, {5.0f, 0.0f, -5.0f}, {5.0f, 0.0f, 5.0f}, {-5.0f, 0.0f, 5.0f}};
            const uint32_t idx[]  = {0, 2, 1, 0, 3, 2};
            ZHLN::Physics::TriangleMesh meshDesc {};
            meshDesc.vertices = {v, 4};
            meshDesc.indices  = {idx, 6};
            const auto meshBody = sim.CreateStaticBody(meshDesc);
            ZHLN::Test::ExpectTrue(meshBody.HasValue());
            const auto hit = sim.Raycast({0.0, 4.0, 0.0}, {0.0f, -1.0f, 0.0f}, 10.0f, ZHLN::Physics::BodyID {});
            ZHLN::Test::ExpectTrue(hit.hasHit && hit.bodyID == meshBody.Value());
            sim.ClearMeshShapeCache();
            return {};
        }

        std::expected<void, ZHLN::Test::TestFailure> modifier_gating_and_nested_mesh_asset_validation() {
            auto  world = MakePhysicsWorld();
            auto& sim   = *world->Simulation();

            const auto matID = sim.RegisterMaterial(ZHLN::Physics::SurfaceMaterial {.friction = 0.6f, .restitution = 0.1f});

            // Duplicate material specification (SurfaceMaterial + PhysicsMaterialID) -> DuplicateExtension.
            const auto dupStatic = sim.CreateStaticBody(ZHLN::COM::InChain(
                ZHLN::Physics::Box {}, ZHLN::Physics::SurfaceMaterial {}, matID));
            ZHLN::Test::ExpectTrue(!dupStatic.HasValue() && dupStatic.Error() == ZHLN::COM::Error::DuplicateExtension);

            const auto dupDynamic = sim.CreateDynamicBody(ZHLN::COM::InChain(
                ZHLN::Physics::Box {}, ZHLN::Physics::SurfaceMaterial {}, matID));
            ZHLN::Test::ExpectTrue(!dupDynamic.HasValue() && dupDynamic.Error() == ZHLN::COM::Error::DuplicateExtension);

            // MovingBroadphase is static-only; Kinematic, Dynamic, and Character reject it.
            const auto movKin = sim.CreateKinematicBody(ZHLN::COM::InChain(
                ZHLN::Physics::Box {}, ZHLN::Physics::MovingBroadphase {}));
            ZHLN::Test::ExpectTrue(!movKin.HasValue() && movKin.Error() == ZHLN::COM::Error::UnsupportedExtension);

            const auto movDyn = sim.CreateDynamicBody(ZHLN::COM::InChain(
                ZHLN::Physics::Box {}, ZHLN::Physics::MovingBroadphase {}));
            ZHLN::Test::ExpectTrue(!movDyn.HasValue() && movDyn.Error() == ZHLN::COM::Error::UnsupportedExtension);

            // SurfaceMaterial / PhysicsMaterialID / Sensor on Character -> UnsupportedExtension; Pose + CharacterBody -> DuplicateExtension.
            const auto charSurf = sim.CreateCharacter(ZHLN::COM::InChain(
                ZHLN::Physics::Capsule {}, ZHLN::Physics::CharacterBody {}, ZHLN::Physics::SurfaceMaterial {}));
            ZHLN::Test::ExpectTrue(!charSurf.HasValue() && charSurf.Error() == ZHLN::COM::Error::UnsupportedExtension);

            const auto charMat = sim.CreateCharacter(ZHLN::COM::InChain(
                ZHLN::Physics::Capsule {}, ZHLN::Physics::CharacterBody {}, matID));
            ZHLN::Test::ExpectTrue(!charMat.HasValue() && charMat.Error() == ZHLN::COM::Error::UnsupportedExtension);

            const auto charSensor = sim.CreateCharacter(ZHLN::COM::InChain(
                ZHLN::Physics::Capsule {}, ZHLN::Physics::CharacterBody {}, ZHLN::Physics::Sensor {}));
            ZHLN::Test::ExpectTrue(!charSensor.HasValue() && charSensor.Error() == ZHLN::COM::Error::UnsupportedExtension);

            const auto charDupPose = sim.CreateCharacter(ZHLN::COM::InChain(
                ZHLN::Physics::Capsule {}, ZHLN::Physics::Pose {}, ZHLN::Physics::CharacterBody {}));
            ZHLN::Test::ExpectTrue(!charDupPose.HasValue() && charDupPose.Error() == ZHLN::COM::Error::DuplicateExtension);

            // Top-level and nested CollisionShapeID validation: Invalid ID -> InvalidArgument, unknown valid ID -> AssetNotCached.
            const auto badTopMesh = sim.CreateStaticBody(ZHLN::Physics::CollisionShapeID {});
            ZHLN::Test::ExpectTrue(!badTopMesh.HasValue() && badTopMesh.Error() == ZHLN::COM::Error::InvalidArgument);

            const auto uncachedTopMesh = sim.CreateStaticBody(ZHLN::Physics::CollisionShapeID {99u});
            ZHLN::Test::ExpectTrue(!uncachedTopMesh.HasValue() && uncachedTopMesh.Error() == ZHLN::COM::Error::AssetNotCached);

            const auto invalidNestedCompound = ZHLN::Physics::MakeCompound(
                ZHLN::Physics::Placed {ZHLN::Physics::CollisionShapeID {}});
            const auto badNestedRes = sim.CreateStaticBody(invalidNestedCompound);
            ZHLN::Test::ExpectTrue(!badNestedRes.HasValue() && badNestedRes.Error() == ZHLN::COM::Error::InvalidArgument);

            const auto uncachedNestedCompound = ZHLN::Physics::MakeCompound(
                ZHLN::Physics::Placed {ZHLN::Physics::Box {{0.5f, 0.5f, 0.5f}}},
                ZHLN::Physics::Placed {ZHLN::Physics::CollisionShapeID {77u}});
            const auto uncachedNestedRes = sim.CreateStaticBody(uncachedNestedCompound);
            ZHLN::Test::ExpectTrue(!uncachedNestedRes.HasValue() && uncachedNestedRes.Error() == ZHLN::COM::Error::AssetNotCached);

            // CreateTriangleMeshShape / DestroyTriangleMeshShape round-trip in standalone LogicWorld:
            // invalid inputs rejected; live bodies survive DestroyTriangleMeshShape; stale ID fails reuse.
            const std::array<ZHLN::FVec3, 3> triVerts {
                ZHLN::FVec3 {0.0f, 0.0f, 0.0f}, ZHLN::FVec3 {2.0f, 0.0f, 0.0f}, ZHLN::FVec3 {0.0f, 2.0f, 0.0f}};
            const std::array<uint32_t, 3> triIdx {0, 1, 2};
            const std::array<uint32_t, 3> badIdx {0, 1, 9};
            const std::array<uint32_t, 3> degenIdx {0, 0, 1};
            ZHLN::Test::ExpectTrue(!sim.CreateTriangleMeshShape({}, {}).HasValue());
            ZHLN::Test::ExpectTrue(!sim.CreateTriangleMeshShape(triVerts, badIdx).HasValue());
            ZHLN::Test::ExpectTrue(!sim.CreateTriangleMeshShape(triVerts, degenIdx).HasValue());

            const auto shapeId = sim.CreateTriangleMeshShape(triVerts, triIdx);
            if (!ZHLN::Test::ExpectTrue(shapeId.HasValue() && shapeId.Value().IsValid())) return {};
            const auto meshBody = sim.CreateStaticBody(shapeId.Value());
            if (!ZHLN::Test::ExpectTrue(meshBody.HasValue())) return {};
            // Nested inside a Compound via CompoundBuilder.
            ZHLN::Physics::CompoundBuilder cb;
            cb.Add(shapeId.Value(), {10.0f, 0.0f, 0.0f});
            std::vector<ZHLN::COM::ChainInNode> compoundScratch;
            const auto compoundBody = sim.CreateStaticBody(cb.View(compoundScratch));
            ZHLN::Test::ExpectTrue(compoundBody.HasValue());

            // Destroying the shape ID invalidates future creates, while existing live bodies stay hit-testable.
            sim.DestroyTriangleMeshShape(shapeId.Value());
            const auto staleBody = sim.CreateStaticBody(shapeId.Value());
            ZHLN::Test::ExpectTrue(!staleBody.HasValue() && staleBody.Error() == ZHLN::COM::Error::AssetNotCached);
            sim.Step(1.0f / 60.0f);
            const auto hit = sim.Raycast(ZHLN::DVec3 {0.25, 0.25, 5.0}, ZHLN::FVec3 {0.0f, 0.0f, -1.0f}, 10.0f, {});
            ZHLN::Test::ExpectTrue(hit.hasHit && hit.bodyID == meshBody.Value());
            return {};
        }

        std::expected<void, ZHLN::Test::TestFailure> nested_compounds_and_compound_builder() {
            auto  world = MakePhysicsWorld();
            auto& sim   = *world->Simulation();

            const auto inner = ZHLN::Physics::MakeCompound(
                ZHLN::Physics::Placed {ZHLN::Physics::Box {{0.4f, 0.4f, 0.4f}}, {-1.0f, 0.0f, 0.0f}},
                ZHLN::Physics::Placed {ZHLN::Physics::Sphere {0.4f}, {1.0f, 0.0f, 0.0f}});
            const auto outer = ZHLN::Physics::MakeCompound(
                ZHLN::Physics::Placed {inner, {0.0f, 1.0f, 0.0f}},
                ZHLN::Physics::Placed {ZHLN::Physics::Capsule {.halfHeight = 0.5f, .radius = 0.25f}, {0.0f, -1.0f, 0.0f}});
            static_assert(ZHLN::Physics::DynamicShape<decltype(outer)>);
            static_assert(ZHLN::Physics::CharacterShape<decltype(outer)>);

            const auto nestedDyn = sim.CreateDynamicBody(outer, ZHLN::Physics::Pose {.position = {0.0, 5.0, 0.0}});
            ZHLN::Test::ExpectTrue(nestedDyn.HasValue() && nestedDyn.Value() != ZHLN::Physics::DynamicBodyID {});

            // Runtime CompoundBuilder with nested Compound child.
            const auto                        innerNodes = inner.MakeNodes();
            std::vector<ZHLN::COM::ChainInNode> scratch;
            ZHLN::Physics::CompoundBuilder    builder;
            builder.Add(ZHLN::Physics::Box {{0.5f, 0.5f, 0.5f}}, {0.0f, 0.0f, 2.0f});
            builder.Add(ZHLN::Physics::Compound {.children = innerNodes}, {0.0f, 2.0f, 0.0f});
            const auto builtBody = sim.CreateStaticBody(builder.View(scratch), ZHLN::Physics::Pose {.position = {10.0, 0.0, 0.0}});
            ZHLN::Test::ExpectTrue(builtBody.HasValue() && builtBody.Value() != ZHLN::Physics::StaticBodyID {});

            // Raycast hits the nested inner sphere at world (10 + 1, 0 + 2, 0) = (11, 2, 0).
            const auto hit = sim.Raycast(DVec3 {11.0, 6.0, 0.0}, FVec3 {0.0f, -1.0f, 0.0f}, 10.0f, {});
            ZHLN::Test::ExpectTrue(hit.hasHit && hit.bodyID == builtBody.Value());
            return {};
        }

        std::expected<void, ZHLN::Test::TestFailure> shapecast_and_convex_overlap_queries() {
            auto  world = MakePhysicsWorld();
            auto& sim   = *world->Simulation();

            const auto wall = sim.CreateStaticBody(
                ZHLN::Physics::Box {{1.0f, 2.0f, 0.5f}},
                ZHLN::Physics::Pose {.position = DVec3 {0.0, 2.0, 6.0}}
            );
            const auto crate = sim.CreateDynamicBody(
                ZHLN::Physics::Box {.halfExtents = {0.5f, 0.5f, 0.5f}},
                ZHLN::Physics::Pose {.position = DVec3 {0.5, 1.0, 1.0}}
            );
            ZHLN::Test::ExpectTrue(wall.HasValue() && crate.HasValue());

            // Sweep a 0.5m sphere from z = 0 along +Z up to 10m, ignoring the crate at z = 1.
            const auto castRes = sim.Shapecast(
                ZHLN::Physics::Sphere {.radius = 0.5f},
                DVec3 {0.0, 2.0, 0.0}, ZHLN::Quat::Identity(),
                FVec3 {0.0f, 0.0f, 1.0f}, 10.0f, crate.Value()
            );
            ZHLN::Test::ExpectTrue(castRes.HasValue() && castRes.Value().hasHit);
            if (castRes.HasValue()) {
                ZHLN::Test::ExpectEq(castRes.Value().bodyID, wall.Value());
                ZHLN::Test::ExpectTrue(castRes.Value().fraction > 0.45f && castRes.Value().fraction < 0.55f);
                ZHLN::Test::ExpectTrue(castRes.Value().contactNormal.z < -0.9f);
            }

            // Shapecast error handling.
            const auto nullCast = sim.Shapecast(nullptr, DVec3 {}, ZHLN::Quat::Identity(), FVec3 {0, 0, 1}, 5.0f, {});
            ZHLN::Test::ExpectTrue(!nullCast.HasValue() && nullCast.Error() == ZHLN::COM::Error::NullArgument);

            const auto nonConvexCast = sim.Shapecast(
                ZHLN::COM::InChain(ZHLN::Physics::Plane {}), DVec3 {}, ZHLN::Quat::Identity(), FVec3 {0, 0, 1}, 5.0f, {});
            ZHLN::Test::ExpectTrue(!nonConvexCast.HasValue() && nonConvexCast.Error() == ZHLN::COM::Error::UnsupportedExtension);

            const auto badDimCast = sim.Shapecast(
                ZHLN::Physics::Sphere {.radius = -1.0f}, DVec3 {}, ZHLN::Quat::Identity(), FVec3 {0, 0, 1}, 5.0f);
            ZHLN::Test::ExpectTrue(!badDimCast.HasValue() && badDimCast.Error() == ZHLN::COM::Error::InvalidArgument);

            // Rotated convex Overlap query catches both crate and wall when stretched along Z.
            const ZHLN::Quat yaw90 = ZHLN::Quat::FromAxisAngle(FVec3 {0.0f, 1.0f, 0.0f}, ZHLN::RadF {std::numbers::pi_v<float> * 0.5f});
            const auto       hits  = sim.Overlap(ZHLN::Physics::Box {{4.0f, 2.0f, 1.0f}}, DVec3 {0.0, 1.5, 3.5}, yaw90);
            ZHLN::Test::ExpectTrue(hits.has_value());
            ZHLN::Test::ExpectTrue(std::ranges::find(*hits, ZHLN::Physics::BodyID(wall.Value())) != hits->end());
            ZHLN::Test::ExpectTrue(std::ranges::find(*hits, ZHLN::Physics::BodyID(crate.Value())) != hits->end());
            const auto badOverlap = sim.Overlap(ZHLN::Physics::Sphere {.radius = -1.0f}, DVec3 {});
            ZHLN::Test::ExpectTrue(!badOverlap.has_value() && badOverlap.error() == ZHLN::COM::Error::InvalidArgument);
            return {};
        }

        std::expected<void, ZHLN::Test::TestFailure> world_space_constraints_and_motor_targets() {
            auto  world = MakePhysicsWorld();
            auto& sim   = *world->Simulation();

            const auto anchor = sim.CreateStaticBody(
                ZHLN::Physics::Box {{0.25f, 0.25f, 0.25f}},
                ZHLN::Physics::Pose {.position = DVec3 {0.0, 10.0, 0.0}}
            );
            const auto bob = sim.CreateDynamicBody(
                ZHLN::Physics::Box {{0.25f, 0.25f, 0.25f}},
                ZHLN::Physics::Pose {.position = DVec3 {2.0, 10.0, 0.0}}
            );
            const auto sliderBody = sim.CreateDynamicBody(
                ZHLN::Physics::Box {{0.25f, 0.25f, 0.25f}},
                ZHLN::Physics::Pose {.position = DVec3 {0.0, 6.0, 0.0}}
            );
            const auto coneBody = sim.CreateDynamicBody(
                ZHLN::Physics::Box {{0.25f, 0.25f, 0.25f}},
                ZHLN::Physics::Pose {.position = DVec3 {0.0, 8.0, 4.0}}
            );
            const auto distBody = sim.CreateDynamicBody(
                ZHLN::Physics::Box {{0.25f, 0.25f, 0.25f}},
                ZHLN::Physics::Pose {.position = DVec3 {-3.0, 10.0, 0.0}}
            );
            ZHLN::Test::ExpectTrue(anchor.HasValue() && bob.HasValue() && sliderBody.HasValue() && coneBody.HasValue() && distBody.HasValue());

            // Hinge at world (0, 10, 0) around +Z with motor target angle -pi/4.
            const auto hinge = sim.CreateConstraint(
                anchor.Value(), bob.Value(),
                ZHLN::Physics::HingeConstraint {
                    .pivot        = FVec3 {0.0f, 10.0f, 0.0f},
                    .axis        = FVec3 {0.0f, 0.0f, 1.0f},
                    .minAngle    = ZHLN::RadF {-std::numbers::pi_v<float> * 0.5f},
                    .maxAngle    = ZHLN::RadF {std::numbers::pi_v<float> * 0.5f},
                    .limitEnabled = true,
                });
            ZHLN::Test::ExpectTrue(hinge.HasValue() && hinge.Value() != ZHLN::Physics::HingeConstraintID {});
            sim.SetTargetAngle(hinge.Value(), ZHLN::RadF {-0.5f});

            // Slider along +X at world (0, 6, 0) driven to targetPosition = +1.5m.
            const auto sliderAnchor = sim.CreateStaticBody(
                ZHLN::Physics::Box {{0.25f, 0.25f, 0.25f}},
                ZHLN::Physics::Pose {.position = DVec3 {0.0, 6.0, 0.0}}
            );
            ZHLN::Test::ExpectTrue(sliderAnchor.HasValue());
            const auto slider = sim.CreateConstraint(
                sliderAnchor.Value(), sliderBody.Value(),
                ZHLN::Physics::SliderConstraint {
                    .space          = ZHLN::Physics::ConstraintSpace::WorldSpace,
                    .pivot          = FVec3 {0.0f, 6.0f, 0.0f},
                    .axis           = FVec3 {1.0f, 0.0f, 0.0f},
                    .minPosition    = -2.0f,
                    .maxPosition    = 2.0f,
                    .limitEnabled   = true,
                    .targetPosition = 1.5f,
                });
            ZHLN::Test::ExpectTrue(slider.HasValue() && slider.Value() != ZHLN::Physics::SliderConstraintID {});
            sim.SetTargetPosition(slider.Value(), 1.5f);

            // Cone constraint at (0, 10, 4) and DistanceConstraint holding distBody within 3.2m of anchor.
            const auto coneAnchor = sim.CreateStaticBody(
                ZHLN::Physics::Box {{0.25f, 0.25f, 0.25f}},
                ZHLN::Physics::Pose {.position = DVec3 {0.0, 10.0, 4.0}}
            );
            ZHLN::Test::ExpectTrue(coneAnchor.HasValue());
            const auto cone = sim.CreateConstraint(
                coneAnchor.Value(), coneBody.Value(),
                ZHLN::Physics::ConeConstraint {
                    .pivot     = FVec3 {0.0f, 10.0f, 4.0f},
                    .axis      = FVec3 {0.0f, -1.0f, 0.0f},
                    .halfAngle = ZHLN::RadF {0.4f},
                });
            const auto dist = sim.CreateConstraint(
                anchor.Value(), distBody.Value(),
                ZHLN::Physics::DistanceConstraint {.minDistance = 2.8f, .maxDistance = 3.2f});
            ZHLN::Test::ExpectTrue(cone.HasValue() && dist.HasValue());

            for (int i = 0; i < 90; ++i) {
                sim.Step(1.0f / 60.0f);
            }

            // Pendulum bob stays ~2m from the hinge pivot (0, 10, 0) instead of free-falling ~22m.
            const auto bobPos = sim.BodyPosition(bob.Value());
            ZHLN::Test::ExpectTrue(bobPos.HasValue());
            if (bobPos.HasValue()) {
                const double r = (bobPos.Value() - DVec3 {0.0, 10.0, 0.0}).Length();
                ZHLN::Test::ExpectTrue(std::abs(r - 2.0) < 0.25);
            }

            // Slider body stayed on Y ~ 6.0 and moved toward +1.5 along X!
            const auto sliderPos = sim.BodyPosition(sliderBody.Value());
            ZHLN::Test::ExpectTrue(sliderPos.HasValue());
            if (sliderPos.HasValue()) {
                ZHLN::Test::ExpectTrue(std::abs(sliderPos.Value().y - 6.0) < 0.2);
                ZHLN::Test::ExpectTrue(sliderPos.Value().x > 0.5);
            }

            // Distance-constrained body stayed within ~3.2m of anchor (0, 10, 0).
            const auto distPos = sim.BodyPosition(distBody.Value());
            ZHLN::Test::ExpectTrue(distPos.HasValue());
            if (distPos.HasValue()) {
                const double d = (distPos.Value() - DVec3 {0.0, 10.0, 0.0}).Length();
                ZHLN::Test::ExpectTrue(d > 2.6 && d < 3.4);
            }

            // Error paths on CreateConstraint.
            const auto selfConstraint = sim.CreateConstraint(anchor.Value(), anchor.Value(), ZHLN::Physics::FixedConstraint {});
            ZHLN::Test::ExpectTrue(!selfConstraint.HasValue() && selfConstraint.Error() == ZHLN::COM::Error::InvalidArgument);

            const auto nullBodyConstraint = sim.CreateConstraint(ZHLN::Physics::BodyID {}, bob.Value(), ZHLN::Physics::PointConstraint {});
            ZHLN::Test::ExpectTrue(!nullBodyConstraint.HasValue() && nullBodyConstraint.Error() == ZHLN::COM::Error::InvalidArgument);

            const auto badLimits = sim.CreateConstraint(
                anchor.Value(), bob.Value(), ZHLN::Physics::DistanceConstraint {.minDistance = 5.0f, .maxDistance = 2.0f});
            ZHLN::Test::ExpectTrue(!badLimits.HasValue() && badLimits.Error() == ZHLN::COM::Error::InvalidArgument);
            return {};
        }

        std::expected<void, ZHLN::Test::TestFailure> sensors_contacts_triggers_queries_and_entity_resolution() {
            auto  world    = MakePhysicsWorld();
            auto& sim      = *world->Simulation();
            auto& entities = *world->Entities();

            const auto floor = sim.CreateStaticBody(
                ZHLN::Physics::Box {{10.0f, 0.5f, 10.0f}},
                ZHLN::Physics::Pose {.position = DVec3 {0.0, -0.5, 0.0}}
            );
            const auto sensor = sim.CreateStaticBody(
                ZHLN::Physics::Box {{1.5f, 0.4f, 1.5f}},
                ZHLN::Physics::Pose {.position = DVec3 {0.0, 2.0, 0.0}},
                ZHLN::Physics::Sensor {}
            );
            const auto ball = sim.CreateDynamicBody(
                ZHLN::Physics::Sphere {0.35f},
                ZHLN::Physics::Pose {.position = DVec3 {0.0, 3.5, 0.0}}
            );
            if (!ZHLN::Test::ExpectTrue(floor.HasValue() && sensor.HasValue() && ball.HasValue())) {
                return {};
            }

            ZHLN::Test::ExpectFalse(sim.IsSensor(floor.Value()));
            ZHLN::Test::ExpectTrue(sim.IsSensor(sensor.Value()));
            ZHLN::Test::ExpectFalse(sim.IsSensor(ball.Value()));

            const ZHLN::Entity sensorEntity = entities.Spawn(ZHLN::Components::SensorComponent {.bodyID = sensor.Value()});
            const ZHLN::Entity ballEntity   = entities.Spawn(ZHLN::Components::DynamicBodyComponent {.bodyID = ball.Value()});
            ZHLN::Test::ExpectTrue(sim.EntityForBody(sensor.Value()) == sensorEntity);
            ZHLN::Test::ExpectTrue(sim.EntityForBody(ball.Value()) == ballEntity);
            ZHLN::Test::ExpectTrue(sim.EntityForBody(floor.Value()) == ZHLN::Entity {});

            // Raycasts and shapecasts pass straight through sensor volumes, while overlap queries include them.
            const auto rayDown = sim.Raycast(DVec3 {0.0, 2.8, 0.0}, FVec3 {0.0f, -1.0f, 0.0f}, 10.0f, ball.Value());
            ZHLN::Test::ExpectTrue(rayDown.hasHit && rayDown.bodyID == floor.Value());

            const auto castDown = sim.Shapecast(
                ZHLN::Physics::Sphere {0.2f}, DVec3 {0.0, 2.8, 0.0}, ZHLN::Quat::Identity(),
                FVec3 {0.0f, -1.0f, 0.0f}, 10.0f, ball.Value()
            );
            ZHLN::Test::ExpectTrue(castDown.HasValue() && castDown.Value().hasHit && castDown.Value().bodyID == floor.Value());

            const auto overlapped = sim.Overlap(ZHLN::Physics::Sphere {0.5f}, DVec3 {0.0, 2.0, 0.0});
            ZHLN::Test::ExpectTrue(overlapped.has_value());
            ZHLN::Test::ExpectTrue(std::ranges::find(*overlapped, ZHLN::Physics::BodyID(sensor.Value())) != overlapped->end());

            bool sawAdded      = false;
            bool sawRemoved    = false;
            bool sawFloorHit   = false;
            for (int step = 0; step < 90; ++step) {
                sim.Step(1.0f / 60.0f);
                for (const auto& ev : sim.TriggerEvents()) {
                    if (ev.sensorBody == sensor.Value() && ev.otherBody == ball.Value()) {
                        ZHLN::Test::ExpectTrue(ev.sensorEntity == sensorEntity);
                        ZHLN::Test::ExpectTrue(ev.otherEntity == ballEntity);
                        if (ev.type == ZHLN::Physics::ContactType::Added) sawAdded = true;
                        if (ev.type == ZHLN::Physics::ContactType::Removed) sawRemoved = true;
                    }
                }
                for (const auto& c : sim.ContactEvents()) {
                    if (c.isSensor) {
                        ZHLN::Test::ExpectEq(c.impulse, 0.0f);
                    } else if (c.body1 == floor.Value() || c.body2 == floor.Value()) {
                        sawFloorHit = true;
                    }
                }
            }
            ZHLN::Test::ExpectTrue(sawAdded);
            ZHLN::Test::ExpectTrue(sawRemoved);
            ZHLN::Test::ExpectTrue(sawFloorHit);

            // Ball fell unimpeded through the sensor at y = 2.0 and came to rest on the floor near y = 0.35.
            const auto finalBallPos = sim.BodyPosition(ball.Value());
            ZHLN::Test::ExpectTrue(finalBallPos.HasValue() && finalBallPos.Value().y < 0.75);

            // CharacterVirtual overlapping a sensor also emits a TriggerEvent resolved to CharacterBodyComponent.
            const auto character = sim.CreateCharacter(
                ZHLN::Physics::Capsule {.halfHeight = 0.5f, .radius = 0.3f},
                ZHLN::Physics::CharacterBody {.position = DVec3 {0.0, 2.0, 0.0}}
            );
            if (ZHLN::Test::ExpectTrue(character.HasValue() && character.Value() != ZHLN::Physics::CharacterID {})) {
                const ZHLN::Entity charEntity =
                    entities.Spawn(ZHLN::Components::CharacterBodyComponent {.bodyID = character.Value()});
                sim.SetVelocity(character.Value(), FVec3 {0.0f, -1.0f, 0.0f});
                sim.Step(1.0f / 60.0f);
                bool sawCharacterTrigger = false;
                for (const auto& ev : sim.TriggerEvents()) {
                    if (ev.sensorBody == sensor.Value() && ev.otherBody == character.Value()) {
                        ZHLN::Test::ExpectTrue(ev.sensorEntity == sensorEntity);
                        ZHLN::Test::ExpectTrue(ev.otherEntity == charEntity);
                        sawCharacterTrigger = true;
                    }
                }
                ZHLN::Test::ExpectTrue(sawCharacterTrigger);
                entities.Despawn(charEntity);
            }

            // Despawning SensorComponent entity and flushing retires the underlying sensor body.
            entities.Despawn(sensorEntity);
            world->Flush();
            ZHLN::Test::ExpectFalse(sim.BodyPosition(sensor.Value()).HasValue());
            ZHLN::Test::ExpectFalse(sim.IsSensor(sensor.Value()));
            return {};
        }
    };
};

} // namespace
