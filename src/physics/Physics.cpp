// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "CharacterManager.hpp"
#include "PhysicsContactEvents.hpp"
#include "PhysicsDebug.hpp"
#include "PhysicsWorld.hpp"
#include "RagdollManager.hpp"
#include "ShapeCache.hpp"
#include "Zahlen/Core/Profiler.hpp"
#include <Zahlen/Core/Array.hpp>
// clang-format off
#include <Jolt/Jolt.h>
// clang-format on
#include <Jolt/Core/Color.h>
#include <Jolt/Core/FixedSizeFreeList.h>
#include <Jolt/Core/JobSystemWithBarrier.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/HeightFieldShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/ScaledShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Skeleton/SkeletonPose.h>
#include <Zahlen/Core/Buffer.h>
#include <Zahlen/Core/Reflection/Enums.hpp>
#include <core/Trace.hpp>
#include <Zahlen/Log.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/Math/Vec4.hpp>
#include <physics/MathConversions.hpp>
#include <physics/Physics.hpp>
#include <Zahlen/Threading/TaskSystem.hpp>
#include <algorithm>
#include <array>
#include <memory>
#include <span>
#include <utility>

namespace ZHLN {

using JPH::uint;

class BPLayerInterfaceImpl final: public JPH::BroadPhaseLayerInterface {
    static constexpr size_t                             kObjectLayerCount = ZHLN::Reflect::EnumCount<Layers::ID>();
    std::array<JPH::BroadPhaseLayer, kObjectLayerCount> mObjectToBroadPhase {};

  public:
    BPLayerInterfaceImpl() {
        mObjectToBroadPhase[static_cast<size_t>(Layers::ID::NON_MOVING)] = JPH::BroadPhaseLayer(static_cast<uint8_t>(BroadPhaseLayers::ID::NON_MOVING));
        mObjectToBroadPhase[static_cast<size_t>(Layers::ID::MOVING)]     = JPH::BroadPhaseLayer(static_cast<uint8_t>(BroadPhaseLayers::ID::MOVING));
    }
    ~BPLayerInterfaceImpl() override;
    [[nodiscard]] auto GetNumBroadPhaseLayers() const -> uint32_t override {
        return static_cast<uint32_t>(ZHLN::Reflect::EnumCount<BroadPhaseLayers::ID>());
    }

    [[nodiscard]] auto GetBroadPhaseLayer(JPH::ObjectLayer inLayer) const -> JPH::BroadPhaseLayer override {
        const auto index = static_cast<size_t>(inLayer);
        return index < mObjectToBroadPhase.size() ? mObjectToBroadPhase[index] : JPH::BroadPhaseLayer {};
    }

#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
    [[nodiscard]] auto GetBroadPhaseLayerName(JPH::BroadPhaseLayer inLayer) const -> const char* override {
        const auto name = ZHLN::Reflect::EnumToString(static_cast<BroadPhaseLayers::ID>(static_cast<uint8_t>(inLayer)));
        return name.data();
    }
#endif
};

class ObjectVsBroadPhaseLayerFilterImpl final: public JPH::ObjectVsBroadPhaseLayerFilter {
  public:
    ~ObjectVsBroadPhaseLayerFilterImpl() override;
    [[nodiscard]] auto ShouldCollide(JPH::ObjectLayer inLayer1, JPH::BroadPhaseLayer inLayer2) const -> bool override {
        switch (static_cast<Layers::ID>(inLayer1)) {
            case Layers::ID::NON_MOVING:
                return inLayer2 == JPH::BroadPhaseLayer(static_cast<uint8_t>(BroadPhaseLayers::ID::MOVING));
            case Layers::ID::MOVING:
                return true;
            default:
                return false;
        }
    }
};

class ObjectLayerPairFilterImpl final: public JPH::ObjectLayerPairFilter {
  public:
    ~ObjectLayerPairFilterImpl() override;
    [[nodiscard]] auto ShouldCollide(JPH::ObjectLayer inObject1, JPH::ObjectLayer inObject2) const -> bool override {
        switch (static_cast<Layers::ID>(inObject1)) {
            case Layers::ID::NON_MOVING:
                return inObject2 == static_cast<JPH::ObjectLayer>(Layers::ID::MOVING);
            case Layers::ID::MOVING:
                return true;
            default:
                return false;
        }
    }
};

BPLayerInterfaceImpl::~BPLayerInterfaceImpl()                           = default;
ObjectVsBroadPhaseLayerFilterImpl::~ObjectVsBroadPhaseLayerFilterImpl() = default;
ObjectLayerPairFilterImpl::~ObjectLayerPairFilterImpl()                 = default;
ZHLN::Physics::ContactListener::~ContactListener()                      = default;

namespace {

class JobSystemFiber final: public JPH::JobSystemWithBarrier {
  public:
    JPH_OVERRIDE_NEW_DELETE

    static void JoltJobThunk(void* arg) {
        auto* job = static_cast<JPH::JobSystem::Job*>(arg);
        job->Execute();
        job->Release();
    }

    JobSystemFiber(uint inMaxJobs, uint inMaxBarriers): JPH::JobSystemWithBarrier(inMaxBarriers) {
        mJobs.Init(inMaxJobs, inMaxJobs);
    }

    ~JobSystemFiber() override = default;

    void WaitIdle() noexcept {
        ZHLN::TaskSystem::Wait(&mInFlight);
    }

    [[nodiscard]] auto GetMaxConcurrency() const -> int override {
        // TaskSystem::Dispatch runs jobs inline when the scheduler is absent.
        // That is still one executor: Jolt sizes job-handle arrays from this
        // value and unconditionally accesses their first element later.
        return std::max(1, static_cast<int>(ZHLN::TaskSystem::GetWorkerCount()));
    }

    auto CreateJob(const char* inName, JPH::ColorArg inColor, const JPH::JobSystem::JobFunction& inJobFunction, JPH::uint32 inNumDependencies = 0)
        -> JPH::JobSystem::JobHandle override {
        const JPH::uint32 index = mJobs.ConstructObject(inName, inColor, this, inJobFunction, inNumDependencies);
        if (index == JPH::FixedSizeFreeList<JPH::JobSystem::Job>::cInvalidObjectIndex) {
            ZHLN::Panic("Jolt: JobSystemFiber exceeded the maximum number of jobs!");
        }
        auto* job = &mJobs.Get(index);
        // Keep the handle alive before dispatch: a zero-dependency job can
        // finish on another worker before CreateJob returns. Jolt starts such
        // jobs immediately; merely constructing their handles leaves the
        // initial graph idle until a barrier happens to execute it.
        JPH::JobSystem::JobHandle handle(job);
        if (inNumDependencies == 0) {
            QueueJob(job);
        }
        return handle;
    }

    void CreateJobs(
        const char* inName, JPH::ColorArg inColor, const JPH::JobSystem::JobFunction& inJobFunction,
        JPH::JobSystem::JobHandle* outJobs, JPH::uint32 inNumJobs, JPH::uint32 inNumDependencies = 0
    ) override {
        if (inNumJobs == 0) {
            return;
        }
        auto** jobs = static_cast<JPH::JobSystem::Job**>(JPH_STACK_ALLOC(inNumJobs * sizeof(JPH::JobSystem::Job*)));
        for (JPH::uint32 i = 0; i < inNumJobs; ++i) {
            const JPH::uint32 index = mJobs.ConstructObject(inName, inColor, this, inJobFunction, inNumDependencies);
            if (index == JPH::FixedSizeFreeList<JPH::JobSystem::Job>::cInvalidObjectIndex) {
                ZHLN::Panic("Jolt: JobSystemFiber exceeded the maximum number of jobs!");
            }
            jobs[i]    = &mJobs.Get(index);
            outJobs[i] = JPH::JobSystem::JobHandle(jobs[i]);
        }
        // QueueJobs AddRefs each job before dispatch, so a zero-dependency
        // job finishing on another worker cannot outlive its handle here.
        if (inNumDependencies == 0) {
            QueueJobs(jobs, inNumJobs);
        }
    }

  protected:
    void QueueJob(JPH::JobSystem::Job* inJob) override {
        inJob->AddRef();

        const ZHLN::TaskSystem::Task task = {.func = JoltJobThunk, .arg = inJob};
        ZHLN::TaskSystem::Dispatch(std::span<const ZHLN::TaskSystem::Task>(&task, 1), &mInFlight);
    }

    void QueueJobs(JPH::JobSystem::Job** inJobs, uint inNumJobs) override {
        if (inNumJobs == 0) {
            return;
        }

        auto* tasks = static_cast<TaskSystem::Task*>(JPH_STACK_ALLOC(inNumJobs * sizeof(TaskSystem::Task)));

        for (uint i = 0; i < inNumJobs; ++i) {
            inJobs[i]->AddRef();
            tasks[i] = {.func = JoltJobThunk, .arg = inJobs[i]};
        }

        ZHLN::TaskSystem::Dispatch(std::span<const ZHLN::TaskSystem::Task>(tasks, inNumJobs), &mInFlight);
    }

    void FreeJob(JPH::JobSystem::Job* inJob) override {
        mJobs.DestructObject(inJob);
    }

  private:
    using AvailableJobs = JPH::FixedSizeFreeList<JPH::JobSystem::Job>;
    ZHLN::TaskSystem::Counter mInFlight;
    AvailableJobs             mJobs;
};

[[nodiscard]] auto
    ReadBodySnapshot(const Physics::BodyTable& bt, const Physics::TransformFrame& snap, Physics::BodyID handle) noexcept -> Physics::BodyStateSnapshot {
    const uint32_t slot = handle.index;
    if (slot >= bt.slotCapacity || bt.generations[slot].load(std::memory_order::acquire) != handle.generation) {
        return {};
    }

    const auto liveState = bt.LoadSlotState(slot);
    if (liveState == Physics::SlotState::Empty || liveState == Physics::SlotState::PendingDestroy) {
        return {};
    }

    if (snap.slotGenerations[slot] == handle.generation) {
        const Physics::SlotState snapState = snap.slotStates[slot];
        if (Physics::GetSlotPredicate(snapState).isActive) {
            const uint32_t dense = snap.slotToDense[slot];
            if (dense < snap.count) {
                const size_t base = static_cast<size_t>(dense) * 4;
                return {
                    .previousPosition =
                        {.x = static_cast<float>(snap.prevPositions[base]),
                         .y = static_cast<float>(snap.prevPositions[base + 1]),
                         .z = static_cast<float>(snap.prevPositions[base + 2])},
                    .currentPosition =
                        {.x = static_cast<float>(snap.positions[base]),
                         .y = static_cast<float>(snap.positions[base + 1]),
                         .z = static_cast<float>(snap.positions[base + 2])},
                    .previousRotation = {snap.prevRotations[base], snap.prevRotations[base + 1], snap.prevRotations[base + 2], snap.prevRotations[base + 3]},
                    .currentRotation  = {snap.rotations[base], snap.rotations[base + 1], snap.rotations[base + 2], snap.rotations[base + 3]},
                    .isCharacter      = (snapState == Physics::SlotState::Character),
                    .valid            = true
                };
            }
        }
    }

    if (liveState == Physics::SlotState::PendingCreateRigid || liveState == Physics::SlotState::PendingCreateChar) {
        const auto spawnPos = JPH::Vec3(bt.spawnPositions[slot]);
        const auto spawnRot = bt.spawnRotations[slot];
        return {
            .previousPosition = {spawnPos.GetX(), spawnPos.GetY(), spawnPos.GetZ()},
            .currentPosition  = {spawnPos.GetX(), spawnPos.GetY(), spawnPos.GetZ()},
            .previousRotation = {spawnRot.GetX(), spawnRot.GetY(), spawnRot.GetZ(), spawnRot.GetW()},
            .currentRotation  = {spawnRot.GetX(), spawnRot.GetY(), spawnRot.GetZ(), spawnRot.GetW()},
            .isCharacter      = (liveState == Physics::SlotState::PendingCreateChar),
            .valid            = true
        };
    }

    return {};
}

} // namespace

struct PhysicsContext::Impl {
    JPH::PhysicsSystem                      physicsSystem;
    std::unique_ptr<JPH::TempAllocatorImpl> tempAllocator;
    JobSystemFiber                          jobSystem {JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsBarriers};

    BPLayerInterfaceImpl              bpLayerInterface;
    ObjectVsBroadPhaseLayerFilterImpl objVsBpFilter;
    ObjectLayerPairFilterImpl         objVsObjFilter;

    Physics::PhysicsWorld    world {};
    Physics::ContactListener contactListener {&world};

    Physics::ShapeCache       shapeCache {};
    Physics::CharacterManager characters {};
    Physics::RagdollManager   ragdolls {};

    std::unique_ptr<Physics::PhysicsDebugRenderer> debugRenderer;

    void FlushPendingSetup() {
        if (world.isStepping.load(std::memory_order::acquire)) {
            return;
        }
        const auto commands = world.mailbox.Drain();
        if (commands.empty()) {
            return;
        }
        world.transforms.BeginWriteFromFront();
        auto& backFrame = world.transforms.GetWriteBuffer();
        world.ProcessCommands(commands, characters, backFrame);
        world.mailbox.ResetDrained();
        world.transforms.PublishTableMetadataToBack(world.bodyTable);
        world.transforms.Swap();
    }
};

PhysicsContext::PhysicsContext(const PhysicsConfig& cfg): _impl(std::make_unique<Impl>()) {
    _impl->tempAllocator = std::make_unique<JPH::TempAllocatorImpl>(cfg.tempAllocatorSize);

    _impl->physicsSystem.SetContactListener(&_impl->contactListener);
    _impl->physicsSystem.Init(
        cfg.maxBodies, 0, cfg.maxBodyPairs, cfg.maxContactConstraints, _impl->bpLayerInterface, _impl->objVsBpFilter, _impl->objVsObjFilter
    );

    _impl->debugRenderer = std::make_unique<Physics::PhysicsDebugRenderer>();
    _impl->world.Init(cfg.maxBodies, &_impl->physicsSystem, &_impl->jobSystem, _impl->tempAllocator.get());
    _impl->characters.Init(cfg.maxBodies, &_impl->world);
}

PhysicsContext::~PhysicsContext() {
    _impl->jobSystem.WaitIdle();
    _impl->ragdolls.Shutdown();
    _impl->FlushPendingSetup();
    _impl->characters.Shutdown();
    _impl->shapeCache.Clear();
    _impl->physicsSystem.SetContactListener(nullptr);
    _impl->world.Shutdown();
}

void PhysicsContext::Step(float deltaTime) {
    ZHLN::ScopedTimer profTimer("Physics (JPH)");
    auto&             world = _impl->world;

    // Phase 1: Command Ingestion (O(1) mailbox swap, lock-free command application onto back frame)
    world.transforms.BeginWriteFromFront();
    auto& backFrame = world.transforms.GetWriteBuffer();
    if (const auto commands = world.mailbox.Drain(); !commands.empty()) {
        world.ProcessCommands(commands, _impl->characters, backFrame);
        world.mailbox.ResetDrained();
    }

    // Phase 2: Simulation (Jolt rigid-body solver + parallel CharacterVirtual integration)
    world.BeginSteppingGate();

    _impl->physicsSystem.Update(deltaTime, 2, _impl->tempAllocator.get(), &_impl->jobSystem);
    _impl->characters.UpdateCharacters(deltaTime, _impl->physicsSystem, *_impl->tempAllocator);
    _impl->jobSystem.WaitIdle();

    world.EndSteppingGate();
    world.time += static_cast<double>(deltaTime);

    // Phase 3: Synchronization (SIMD scatter into inactive back TransformBuffer)
    world.Synchronize(&_impl->physicsSystem, _impl->characters.ActiveSpan(), backFrame);

    // Phase 4: Publish Snapshot (atomic release flip of frontIndex)
    world.transforms.Swap();
}

auto PhysicsContext::GetWorld() const -> const Physics::PhysicsWorld& {
    return _impl->world;
}

auto PhysicsContext::GetActiveBodyCount() const -> uint32_t {
    return _impl->physicsSystem.GetNumActiveBodies(JPH::EBodyType::RigidBody);
}

auto PhysicsContext::GetMemoryUsage() const -> size_t {
    return _impl->tempAllocator->GetSize();
}

void PhysicsContext::TraceDiagnostics() const {
    ZHLN::Trace(_impl->world);
}

auto PhysicsContext::CreateTriangleMeshShape(
    std::span<const FVec3> vertices, std::span<const uint32_t> indices
) noexcept -> Physics::CollisionShapeID {
    return _impl->shapeCache.CreateTriangleMeshShape(vertices, indices);
}

void PhysicsContext::DestroyTriangleMeshShape(Physics::CollisionShapeID id) noexcept {
    _impl->shapeCache.DestroyTriangleMeshShape(id);
}

auto PhysicsContext::HasTriangleMeshShape(Physics::CollisionShapeID id) const noexcept -> bool {
    return _impl->shapeCache.HasTriangleMeshShape(id);
}

void PhysicsContext::ClearMeshShapeCache() noexcept {
    _impl->shapeCache.ClearMeshes();
}

void PhysicsContext::OptimizeBroadphase() {
    _impl->FlushPendingSetup();
    _impl->physicsSystem.OptimizeBroadPhase();
}

auto PhysicsContext::ResolveShape(const Physics::ShapeVariant& shape, FVec3 scale) -> JPH::ShapeRefC {
    JPH::ShapeRefC pinned = std::visit([this](const auto& s) -> JPH::ShapeRefC { return _impl->shapeCache.Resolve(s); }, shape);
    if (pinned == nullptr) {
        return nullptr;
    }
    const JPH::Vec3 joltScale(scale.x, scale.y, scale.z);
    if (!joltScale.IsClose(JPH::Vec3::sReplicate(1.0f), 1e-5f)) {
        JPH::ScaledShapeSettings settings(pinned, joltScale);
        const JPH::Shape::ShapeResult result = settings.Create();
        if (!result.IsValid())
            return nullptr;
        pinned = result.Get();
    }
    return pinned;
}

auto PhysicsContext::ResolveConvexShape(const Physics::ConvexShapeVariant& shape) const -> JPH::ShapeRefC {
    return std::visit([this](const auto& s) -> JPH::ShapeRefC { return _impl->shapeCache.Resolve(s); }, shape);
}

auto PhysicsContext::CreateRigidBodyCore(const JPH::ShapeRefC& pinnedShape, DVec3 pos, FVec4 rot, JPH::EMotionType jm,
                                          Layers::ID jl, JPH::EActivation activation, FVec3 velocity, uint32_t materialID,
                                          uint32_t category, uint32_t mask, bool isSensor,
                                          bool collideKinematicVsNonDynamic) -> Physics::BodyID {
    if (pinnedShape == nullptr) {
        return Physics::BodyID {};
    }

    auto&                 world = _impl->world;
    auto&                 bt    = world.bodyTable;
    const Physics::BodyID handle =
        bt.ReserveSlot(Physics::SlotState::PendingCreateRigid, jm, JPH::RVec3(pos.x, pos.y, pos.z), JPH::Quat(rot.x, rot.y, rot.z, rot.w));
    bt.slotIsSensor[handle.index].store(isSensor ? 1u : 0u, std::memory_order::release);

    uint32_t precreatedBodyID = JPH::BodyID::cInvalidBodyID;
    if (world.EnterIdleJoltMutation()) {
        const Physics::MaterialData mat = world.ResolveMaterial(materialID);
        JPH::BodyCreationSettings   settings(
            pinnedShape, JPH::RVec3(pos.x, pos.y, pos.z), JPH::Quat(rot.x, rot.y, rot.z, rot.w), jm, static_cast<JPH::ObjectLayer>(jl)
        );
        settings.mUserData                     = handle.Pack();
        settings.mFriction                     = mat.friction;
        settings.mRestitution                  = mat.restitution;
        settings.mIsSensor                     = isSensor;
        settings.mCollideKinematicVsNonDynamic = collideKinematicVsNonDynamic;

        if (jm == JPH::EMotionType::Dynamic) {
            settings.mAllowSleeping = true;
            settings.mMotionQuality = JPH::EMotionQuality::LinearCast;
            settings.mLinearVelocity = JPH::Vec3(velocity.x, velocity.y, velocity.z);
        }

        const JPH::BodyID id =
            world.bodyInterface->CreateAndAddBody(settings, (jm == JPH::EMotionType::Static) ? JPH::EActivation::DontActivate : activation);
        precreatedBodyID = id.GetIndexAndSequenceNumber();

        bt.slotBodyIDs[handle.index].store(precreatedBodyID, std::memory_order::release);
        bt.slotMaterialIDs[handle.index].store(materialID, std::memory_order::relaxed);

        const uint32_t jIdx = precreatedBodyID & JPH::BodyID::cMaxBodyIndex;
        ZHLN::Assert(jIdx < bt.joltIndexToBodyID.size(), "PhysicsContext::CreateRigidBodyCore: jIdx ({}) exceeds joltIndexToBodyID!", jIdx);
        bt.joltIndexToBodyID[jIdx].store(handle.Pack(), std::memory_order::release);

        world.LeaveIdleJoltMutation();
    }

    Physics::Command cmd {};
    cmd.type                = Physics::CommandType::CreateRigidBody;
    cmd.shape               = pinnedShape;
    cmd.payload.createRigid = Physics::CreateRigidPayload {
        .bodyID                       = handle,
        .px                           = static_cast<JPH::Real>(pos.x),
        .py                           = static_cast<JPH::Real>(pos.y),
        .pz                           = static_cast<JPH::Real>(pos.z),
        .rx                           = rot.x,
        .ry                           = rot.y,
        .rz                           = rot.z,
        .rw                           = rot.w,
        .vx                           = velocity.x,
        .vy                           = velocity.y,
        .vz                           = velocity.z,
        .precreatedBodyID             = precreatedBodyID,
        .materialID                   = materialID,
        .category                     = category,
        .mask                         = mask,
        .motion                       = jm,
        .layer                        = jl,
        .activation                   = activation,
        .isSensor                     = isSensor,
        .collideKinematicVsNonDynamic = collideKinematicVsNonDynamic,
    };
    world.mailbox.Enqueue(std::move(cmd));
    return handle;
}

auto PhysicsContext::CreateStaticBodyImpl(const Physics::ShapeVariant& shape, const Physics::Pose& pose,
                                          const Physics::BodyModifiers& mods) -> Physics::StaticBodyID {
    const uint32_t materialID = mods.hasMaterialID ? static_cast<uint32_t>(mods.materialID) :
                                (mods.hasSurface ? static_cast<uint32_t>(RegisterMaterial(mods.surface)) : 0u);
    const auto     layer = mods.movingBroadphase ? Layers::ID::MOVING : Layers::ID::NON_MOVING;
    const JPH::ShapeRefC pinned = ResolveShape(shape, pose.scale);
    const Physics::BodyID body =
        CreateRigidBodyCore(pinned, pose.position, FVec4 {pose.rotation.x, pose.rotation.y, pose.rotation.z, pose.rotation.w},
                            JPH::EMotionType::Static, layer, JPH::EActivation::DontActivate, FVec3::Zero(), materialID,
                            mods.filter.category, mods.filter.mask, mods.isSensor, false);
    return Physics::StaticBodyID::From(body);
}

auto PhysicsContext::CreateKinematicBodyImpl(const Physics::ShapeVariant& shape, const Physics::Pose& pose,
                                             const Physics::BodyModifiers& mods) -> Physics::KinematicBodyID {
    const uint32_t materialID = mods.hasMaterialID ? static_cast<uint32_t>(mods.materialID) :
                                (mods.hasSurface ? static_cast<uint32_t>(RegisterMaterial(mods.surface)) : 0u);
    const JPH::EActivation activation = mods.isSensor ? JPH::EActivation::Activate : JPH::EActivation::DontActivate;
    const JPH::ShapeRefC pinned = ResolveShape(shape, pose.scale);
    const Physics::BodyID body =
        CreateRigidBodyCore(pinned, pose.position, FVec4 {pose.rotation.x, pose.rotation.y, pose.rotation.z, pose.rotation.w},
                            JPH::EMotionType::Kinematic, Layers::ID::MOVING, activation, FVec3::Zero(),
                            materialID, mods.filter.category, mods.filter.mask, mods.isSensor,
                            mods.isSensor && mods.detectStaticBodies);
    return Physics::KinematicBodyID::From(body);
}

auto PhysicsContext::CreateDynamicBodyImpl(const Physics::ShapeVariant& shape, const Physics::Pose& pose,
                                           const Physics::DynamicMotion& motion, const Physics::BodyModifiers& mods)
    -> Physics::DynamicBodyID {
    const uint32_t materialID = mods.hasMaterialID ? static_cast<uint32_t>(mods.materialID) :
                                (mods.hasSurface ? static_cast<uint32_t>(RegisterMaterial(mods.surface)) : 0u);
    const JPH::EActivation activation = motion.startAsleep ? JPH::EActivation::DontActivate : JPH::EActivation::Activate;
    const JPH::ShapeRefC pinned = ResolveShape(shape, pose.scale);
    const Physics::BodyID body =
        CreateRigidBodyCore(pinned, pose.position, FVec4 {pose.rotation.x, pose.rotation.y, pose.rotation.z, pose.rotation.w},
                            JPH::EMotionType::Dynamic, Layers::ID::MOVING, activation, motion.velocity, materialID,
                            mods.filter.category, mods.filter.mask, mods.isSensor,
                            mods.isSensor && mods.detectStaticBodies);
    return Physics::DynamicBodyID::From(body);
}

auto PhysicsContext::CreateCharacterImpl(const Physics::ShapeVariant& shape, const Physics::CharacterBody& role,
                                         const Physics::BodyModifiers& mods) -> Physics::CharacterID {
    const JPH::ShapeRefC charShape =
        std::visit([this](const auto& variant) -> JPH::ShapeRefC { return _impl->shapeCache.Resolve(variant); }, shape);
    if (charShape == nullptr) {
        return Physics::CharacterID {};
    }
    // Jolt's plane is X . Normal + Constant = 0, so the supporting half-space
    // is n.p + c <= 0. An explicit CharacterBody::supportingVolume ships its
    // components verbatim; absent, the lower half of the resolved shape's
    // bounds (contacts up to the bounds' mid-height count as floor support).
    Physics::Plane supportingVolume {};
    if (role.supportingVolume.HasValue()) {
        supportingVolume = role.supportingVolume.Value();
    } else {
        const JPH::AABox bounds = charShape->GetLocalBounds();
        supportingVolume        = Physics::Plane {.constant = -(bounds.mMin.GetY() + bounds.mMax.GetY()) * 0.5F};
    }
    return Physics::CharacterID::From(CreateCharacterBody(charShape, supportingVolume, role, mods));
}

namespace Physics {

auto GetBodyID(const PhysicsWorld& world, BodyID handle) -> JPH::BodyID {
    const auto& bt = world.bodyTable;
    if (handle.index >= bt.slotCapacity) {
        return {};
    }
    if (bt.generations[handle.index].load(std::memory_order::acquire) != handle.generation) {
        return {};
    }
    const SlotState state = bt.LoadSlotState(handle.index);
    if (state != SlotState::Alive && state != SlotState::PendingCreateRigid) {
        return {};
    }
    return JPH::BodyID(bt.slotBodyIDs[handle.index].load(std::memory_order::acquire));
}

auto CreateMeshShape(const VertexPosition* vertices, uint32_t vertexCount, const uint32_t* indices, uint32_t indexCount) -> JPH::ShapeRefC {
    if (vertexCount < 3 || indexCount < 3 || (indexCount % 3) != 0) {
        return nullptr;
    }

    JPH::VertexList joltVertices;
    joltVertices.reserve(vertexCount);
    for (uint32_t i = 0; i < vertexCount; ++i) {
        joltVertices.push_back(JPH::Float3(vertices[i].position[0], vertices[i].position[1], vertices[i].position[2]));
    }

    JPH::IndexedTriangleList joltTriangles;
    joltTriangles.reserve(indexCount / 3);
    for (uint32_t i = 0; i < indexCount; i += 3) {
        const uint32_t i1 = indices[i + 0];
        const uint32_t i2 = indices[i + 1];
        const uint32_t i3 = indices[i + 2];

        if (i1 == i2 || i2 == i3 || i1 == i3) {
            continue;
        }

        joltTriangles.push_back(JPH::IndexedTriangle(i1, i2, i3, 0, 0));
    }

    if (joltTriangles.empty()) {
        return nullptr;
    }

    JPH::MeshShapeSettings        settings(std::move(joltVertices), std::move(joltTriangles));
    const JPH::Shape::ShapeResult result = settings.Create();
    return result.HasError() ? nullptr : result.Get();
}

auto CreateHeightFieldShape(const float* heights, int sampleCount, float worldSize) -> JPH::ShapeRefC {
    JPH::HeightFieldShapeSettings settings;
    settings.mSampleCount = static_cast<uint32_t>(sampleCount);
    settings.mHeightSamples.resize(static_cast<size_t>(sampleCount) * static_cast<size_t>(sampleCount));

    for (int i = 0; i < sampleCount * sampleCount; ++i) {
        settings.mHeightSamples[static_cast<size_t>(i)] = heights[i];
    }

    const float step = worldSize / static_cast<float>(sampleCount - 1);
    settings.mOffset = JPH::Vec3(-worldSize * 0.5f, 0.0f, -worldSize * 0.5f);
    settings.mScale  = JPH::Vec3(step, 1.0f, step);

    const JPH::Shape::ShapeResult result = settings.Create();
    return result.HasError() ? nullptr : result.Get();
}

} // namespace Physics

auto PhysicsContext::CharacterVelocity(Physics::CharacterID handle) const -> ZHLN::FVec3 {
    return Physics::FromJoltVector(GetCharacterVelocity(handle));
}

auto PhysicsContext::CreateCharacterBody(const JPH::ShapeRefC& pinnedShape, const Physics::Plane& supportingVolume,
                                         const Physics::CharacterBody& role,
                                         const Physics::BodyModifiers& mods) -> Physics::BodyID {
    auto* impl  = _impl.get();
    auto& world = impl->world;

    if (pinnedShape == nullptr) {
        return Physics::BodyID {};
    }

    // Cache centre-to-feet ground offset once at creation so gameplay never
    // queries Jolt shape bounds on hot steering ticks.
    const float groundOffset = pinnedShape->GetLocalBounds().mMax.GetY();

    const Physics::BodyID handle = world.bodyTable.ReserveSlot(
        Physics::SlotState::PendingCreateChar, JPH::EMotionType::Kinematic,
        JPH::RVec3(role.position.x, role.position.y, role.position.z), JPH::Quat::sIdentity()
    );
    impl->characters.InitReservedSlot(handle, groundOffset);

    Physics::Command cmd {};
    cmd.type               = Physics::CommandType::CreateCharacter;
    cmd.shape              = pinnedShape;
    cmd.payload.createChar = Physics::CreateCharacterPayload {
        .bodyID                   = handle,
        .px                       = static_cast<JPH::Real>(role.position.x),
        .py                       = static_cast<JPH::Real>(role.position.y),
        .pz                       = static_cast<JPH::Real>(role.position.z),
        .maxSlopeAngle            = role.maxSlopeAngle.value,
        .maxStrength              = role.maxStrength,
        .characterPadding         = role.padding,
        .penetrationRecoverySpeed = role.penetrationRecoverySpeed,
        .planeNx                  = supportingVolume.normal.x,
        .planeNy                  = supportingVolume.normal.y,
        .planeNz                  = supportingVolume.normal.z,
        .planeC                   = supportingVolume.constant,
        .category                 = mods.filter.category,
        .mask                     = mods.filter.mask,
    };
    world.mailbox.Enqueue(std::move(cmd));
    return handle;
}

void PhysicsContext::SetCollisionFilter(Physics::BodyID handle, Physics::CollisionFilter filter) {
    Physics::Command cmd {};
    cmd.type              = Physics::CommandType::SetCollisionFilter;
    cmd.payload.setFilter = Physics::SetFilterPayload {
        .bodyID   = handle,
        .category = filter.category,
        .mask     = filter.mask,
    };
    _impl->world.mailbox.Enqueue(std::move(cmd));
}

auto PhysicsContext::GetDebugDrawData(bool drawShapes, bool drawConstraints, bool wireframe) const -> Physics::DebugDrawData {
    auto* impl = _impl.get();
    impl->debugRenderer->Clear();

    if (impl->world.isStepping.load(std::memory_order::acquire)) {
        return {};
    }

    JPH::BodyManager::DrawSettings settings;
    settings.mDrawShape                 = drawShapes;
    settings.mDrawShapeWireframe        = wireframe;
    settings.mDrawBoundingBox           = false;
    settings.mDrawCenterOfMassTransform = false;

    if (drawShapes) {
        impl->physicsSystem.DrawBodies(settings, impl->debugRenderer.get());
    }
    if (drawConstraints) {
        impl->physicsSystem.DrawConstraints(impl->debugRenderer.get());
    }

    return {
        .lines         = impl->debugRenderer->lines.data(),
        .lineCount     = impl->debugRenderer->lines.size(),
        .triangles     = impl->debugRenderer->triangles.data(),
        .triangleCount = impl->debugRenderer->triangles.size(),
    };
}

void PhysicsContext::SetVelocity(Physics::CharacterID handle, ZHLN::FVec3 velocity) {
    if (!_impl->characters.RecordDesiredVelocity(handle, JPH::Vec3(velocity.x, velocity.y, velocity.z))) {
        return;
    }
    Physics::Command cmd {};
    cmd.type                = Physics::CommandType::SetCharacterVelocity;
    cmd.payload.setVelocity = Physics::SetVelocityPayload {
        .bodyID = handle,
        .vx     = velocity.x,
        .vy     = velocity.y,
        .vz     = velocity.z,
    };
    _impl->world.mailbox.Enqueue(std::move(cmd));
}

void PhysicsContext::SetPose(Physics::CharacterID handle, ZHLN::DVec3 position) {
    auto& bt = _impl->world.bodyTable;
    if (handle.index >= bt.slotCapacity || bt.generations[handle.index].load(std::memory_order::acquire) != handle.generation) {
        return;
    }
    Physics::Command cmd {};
    cmd.type                = Physics::CommandType::SetCharacterPosition;
    cmd.payload.setPosition = Physics::SetPositionPayload {
        .bodyID = handle,
        .px     = static_cast<JPH::Real>(position.x),
        .py     = static_cast<JPH::Real>(position.y),
        .pz     = static_cast<JPH::Real>(position.z),
    };
    _impl->world.mailbox.Enqueue(std::move(cmd));
}

void PhysicsContext::SetPose(Physics::KinematicBodyID handle, ZHLN::DVec3 position, ZHLN::Quat rotation) {
    auto& bt = _impl->world.bodyTable;
    if (handle.index >= bt.slotCapacity || bt.generations[handle.index].load(std::memory_order::acquire) != handle.generation) {
        return;
    }
    Physics::Command cmd {};
    cmd.type                     = Physics::CommandType::SetKinematicPose;
    cmd.payload.setKinematicPose = Physics::SetKinematicPosePayload {
        .bodyID = handle,
        .px     = static_cast<JPH::Real>(position.x),
        .py     = static_cast<JPH::Real>(position.y),
        .pz     = static_cast<JPH::Real>(position.z),
        .rx     = rotation.x,
        .ry     = rotation.y,
        .rz     = rotation.z,
        .rw     = rotation.w,
    };
    _impl->world.mailbox.Enqueue(std::move(cmd));
}

void PhysicsContext::SetVelocity(Physics::DynamicBodyID handle, ZHLN::FVec3 velocity) {
    auto& bt = _impl->world.bodyTable;
    if (handle.index >= bt.slotCapacity || bt.generations[handle.index].load(std::memory_order::acquire) != handle.generation) {
        return;
    }
    Physics::Command cmd {};
    cmd.type                = Physics::CommandType::SetLinearVelocity;
    cmd.payload.setVelocity = Physics::SetVelocityPayload {
        .bodyID = handle,
        .vx     = velocity.x,
        .vy     = velocity.y,
        .vz     = velocity.z,
    };
    _impl->world.mailbox.Enqueue(std::move(cmd));
}

auto PhysicsContext::GetCharacterVelocity(Physics::CharacterID handle) const -> JPH::Vec3 {
    return _impl->characters.GetVelocity(handle);
}

auto PhysicsContext::GetCharacterGroundOffset(Physics::CharacterID handle) const -> float {
    return _impl->characters.GetGroundOffset(handle);
}

auto PhysicsContext::IsCharacterOnGround(Physics::CharacterID handle) const -> bool {
    const auto&    world = _impl->world;
    const auto&    bt    = world.bodyTable;
    const uint32_t slot  = handle.index;
    if (slot >= bt.slotCapacity || bt.generations[slot].load(std::memory_order::acquire) != handle.generation) {
        return false;
    }
    if (bt.LoadSlotState(slot) != Physics::SlotState::Character) {
        return false;
    }

    const Physics::TransformFrame& snap = world.transforms.GetReadSnapshot();
    if (snap.slotGenerations[slot] != handle.generation || snap.slotStates[slot] != Physics::SlotState::Character) {
        return false;
    }
    const uint32_t dense = snap.slotToDense[slot];
    return dense < snap.count && (snap.characterFlags[dense] & Physics::kCharacterFlagOnGround) != 0u;
}

auto PhysicsContext::IsBodyDynamic(Physics::BodyID handle) const -> bool {
    const auto&    bt   = _impl->world.bodyTable;
    const uint32_t slot = handle.index;
    if (slot >= bt.slotCapacity || bt.generations[slot].load(std::memory_order::acquire) != handle.generation) {
        return false;
    }

    const Physics::SlotState state = bt.LoadSlotState(slot);
    if (state != Physics::SlotState::Alive && state != Physics::SlotState::PendingCreateRigid) {
        return false;
    }

    return bt.slotMotionTypes[slot].load(std::memory_order::acquire) == JPH::EMotionType::Dynamic;
}

namespace {

// Shared slot proof for the As* narrowers: the generation must match and the
// state must be one a rigid body occupies (alive or queued for creation).
[[nodiscard]] auto RigidSlotValid(const Physics::BodyTable& bt, Physics::BodyID body) noexcept -> bool {
    if (body.index >= bt.slotCapacity || bt.generations[body.index].load(std::memory_order::acquire) != body.generation) {
        return false;
    }
    const Physics::SlotState state = bt.LoadSlotState(body.index);
    return state == Physics::SlotState::Alive || state == Physics::SlotState::PendingCreateRigid;
}

} // namespace

auto PhysicsContext::AsDynamic(Physics::BodyID body) const noexcept -> Physics::DynamicBodyID {
    const auto& bt = _impl->world.bodyTable;
    if (!RigidSlotValid(bt, body)) {
        return {};
    }
    if (bt.slotMotionTypes[body.index].load(std::memory_order::acquire) != JPH::EMotionType::Dynamic) {
        return {};
    }
    return Physics::DynamicBodyID::From(body);
}

auto PhysicsContext::IsSensor(Physics::BodyID handle) const noexcept -> bool {
    const auto& bt = _impl->world.bodyTable;
    if (!RigidSlotValid(bt, handle)) {
        return false;
    }
    return bt.slotIsSensor[handle.index].load(std::memory_order::acquire) != 0u;
}

auto PhysicsContext::AsKinematic(Physics::BodyID body) const noexcept -> Physics::KinematicBodyID {
    const auto& bt = _impl->world.bodyTable;
    if (!RigidSlotValid(bt, body)) {
        return {};
    }
    if (bt.slotMotionTypes[body.index].load(std::memory_order::acquire) != JPH::EMotionType::Kinematic) {
        return {};
    }
    return Physics::KinematicBodyID::From(body);
}

auto PhysicsContext::AsCharacter(Physics::BodyID body) const noexcept -> Physics::CharacterID {
    const auto& bt = _impl->world.bodyTable;
    if (body.index >= bt.slotCapacity || bt.generations[body.index].load(std::memory_order::acquire) != body.generation) {
        return {};
    }
    const Physics::SlotState state = bt.LoadSlotState(body.index);
    if (state != Physics::SlotState::Character && state != Physics::SlotState::PendingCreateChar) {
        return {};
    }
    return Physics::CharacterID::From(body);
}

auto PhysicsContext::GetPositionBuffer() const -> BufferView {
    const Physics::TransformFrame& snap = _impl->world.transforms.GetReadSnapshot();
    BufferView                     view {};
    view.buf        = snap.positions;
    view.itemsize   = sizeof(JPH::Real);
    view.strides[0] = sizeof(JPH::Real) * 4;
    view.shape[0]   = snap.count;
    view.ndim       = 1;
    view.format[0]  = (sizeof(JPH::Real) == 8) ? 'd' : 'f';
    return view;
}

auto PhysicsContext::GetRotation(JPH::BodyID bodyID) const -> JPH::Quat {
    return _impl->world.bodyInterface->GetRotation(bodyID);
}

auto PhysicsContext::GetBodyID(JPH::BodyID bodyID) const -> Physics::BodyID {
    if (bodyID.IsInvalid()) {
        return Physics::BodyID {};
    }
    const auto&    bt   = _impl->world.bodyTable;
    const uint32_t jIdx = bodyID.GetIndexAndSequenceNumber() & JPH::BodyID::cMaxBodyIndex;
    if (jIdx >= bt.joltIndexToBodyID.size()) {
        return Physics::BodyID {};
    }
    const uint64_t rawData = bt.joltIndexToBodyID[jIdx].load(std::memory_order::acquire);
    return rawData != 0u ? Physics::BodyID::Unpack(rawData) : Physics::BodyID {};
}

auto PhysicsContext::RegisterRagdoll(JPH::Ref<JPH::Ragdoll>) -> Physics::RagdollID {
    return Physics::RagdollID {};
}

auto PhysicsContext::CreateSkeletalRagdoll(JPH::Ref<JPH::Skeleton> skeleton, std::span<const Physics::RagdollPartParams> parts) -> Physics::RagdollID {
    return _impl->ragdolls.CreateSkeletalRagdoll(_impl->physicsSystem, std::move(skeleton), parts);
}

void PhysicsContext::DestroyRagdoll(Physics::RagdollID handle) noexcept {
    _impl->ragdolls.DestroyRagdolls(std::span {&handle, 1});
}

void PhysicsContext::DestroyRagdolls(std::span<const Physics::RagdollID> handles) noexcept {
    _impl->ragdolls.DestroyRagdolls(handles);
}

auto PhysicsContext::GetRagdoll(Physics::RagdollID handle) const noexcept -> ZHLN::Optional<JPH::Ragdoll&> {
    return _impl->ragdolls.GetRagdoll(handle);
}

void PhysicsContext::ActivateRagdoll(Physics::RagdollID handle, const JPH::SkeletonPose& pose, ZHLN::FVec3 initialVelocity) noexcept {
    _impl->ragdolls.ActivateRagdoll(handle, pose, JPH::Vec3(initialVelocity.x, initialVelocity.y, initialVelocity.z));
}

void PhysicsContext::RemoveRagdoll(Physics::RagdollID handle) noexcept {
    _impl->ragdolls.RemoveRagdoll(handle);
}

void PhysicsContext::DriveRagdollPose(Physics::RagdollID handle, const JPH::SkeletonPose& pose) noexcept {
    _impl->ragdolls.DriveRagdollPose(handle, pose);
}

void PhysicsContext::AddRagdollImpulse(Physics::RagdollID handle, uint32_t jointIndex, ZHLN::FVec3 impulse) noexcept {
    _impl->ragdolls.AddRagdollImpulse(handle, jointIndex, JPH::Vec3(impulse.x, impulse.y, impulse.z), *_impl->world.bodyInterface);
}

auto PhysicsContext::GetRagdollPose(Physics::RagdollID handle, JPH::RVec3& outRootOffset, JPH::Mat44* outWorldJoints) const noexcept -> bool {
    return _impl->ragdolls.GetRagdollPose(handle, outRootOffset, outWorldJoints);
}

auto PhysicsContext::BodyPosition(Physics::BodyID handle) const noexcept -> std::optional<DVec3> {
    const auto&    world = _impl->world;
    const auto&    bt    = world.bodyTable;
    const uint32_t slot  = handle.index;
    if (slot >= bt.slotCapacity || bt.generations[slot].load(std::memory_order::acquire) != handle.generation) {
        return std::nullopt;
    }

    const Physics::SlotState liveState = bt.LoadSlotState(slot);
    if (liveState == Physics::SlotState::Empty || liveState == Physics::SlotState::PendingDestroy) {
        return std::nullopt;
    }

    const Physics::TransformFrame& snap = world.transforms.GetReadSnapshot();
    if (snap.slotGenerations[slot] == handle.generation) {
        const Physics::SlotState snapState = snap.slotStates[slot];
        if (Physics::GetSlotPredicate(snapState).isActive) {
            const uint32_t dense = snap.slotToDense[slot];
            if (dense < snap.count) {
                const size_t base = static_cast<size_t>(dense) * 4;
                return DVec3 {snap.positions[base], snap.positions[base + 1], snap.positions[base + 2]};
            }
        }
    }

    if (liveState == Physics::SlotState::PendingCreateRigid || liveState == Physics::SlotState::PendingCreateChar) {
        return Physics::FromJoltPosition(bt.spawnPositions[slot]);
    }

    return std::nullopt;
}

auto PhysicsContext::BodyState(Physics::BodyID handle) const noexcept -> Physics::BodyStateSnapshot {
    const auto&                    world = _impl->world;
    const Physics::TransformFrame& snap  = world.transforms.GetReadSnapshot();
    return ReadBodySnapshot(world.bodyTable, snap, handle); // .valid is the staleness proof
}

auto PhysicsContext::BodyLinearVelocity(Physics::BodyID handle) const noexcept -> std::optional<FVec3> {
    const auto&       world  = _impl->world;
    const JPH::BodyID bodyID = Physics::GetBodyID(world, handle);
    if (bodyID.IsInvalid()) {
        return std::nullopt;
    }
    return Physics::FromJoltVector(_impl->physicsSystem.GetBodyInterface().GetLinearVelocity(bodyID));
}

void PhysicsContext::FillBodyStates(std::span<const Physics::BodyID> handles, std::span<Physics::BodyStateSnapshot> outStates) const noexcept {
    if (outStates.size() != handles.size()) {
        for (auto& state: outStates) {
            state = {};
        }
        return;
    }

    const auto&                    world = _impl->world;
    const Physics::BodyTable&      bt    = world.bodyTable;
    const Physics::TransformFrame& snap  = world.transforms.GetReadSnapshot();

    for (size_t i = 0; i < handles.size(); ++i) {
        outStates[i] = ReadBodySnapshot(bt, snap, handles[i]);
    }
}

void PhysicsContext::DestroyBody(Physics::BodyID handle) {
    DestroyBodies(std::span {&handle, 1});
}

void PhysicsContext::DestroyBodies(std::span<const Physics::BodyID> handles) {
    if (handles.empty()) {
        return;
    }
    auto& world = _impl->world;
    auto& bt    = world.bodyTable;

    JPH::Array<Physics::Command> batch;
    batch.reserve(handles.size());
    for (const auto handle: handles) {
        if (bt.MarkPendingDestroy(handle)) {
            Physics::Command cmd {};
            cmd.type           = Physics::CommandType::DestroyBody;
            cmd.payload.bodyID = handle;
            batch.push_back(std::move(cmd));
        }
    }
    if (!batch.empty()) {
        world.mailbox.EnqueueBatch(std::span<Physics::Command>(batch.data(), batch.size()));
    }
}

auto PhysicsContext::RegisterMaterial(Physics::SurfaceMaterial material) -> Physics::PhysicsMaterialID {
    return Physics::PhysicsMaterialID {GetInternalWorld().GetOrRegisterMaterial(material.friction, material.restitution)};
}

void PhysicsContext::AddImpulse(Physics::DynamicBodyID handle, ZHLN::FVec3 impulse) {
    auto& bt = _impl->world.bodyTable;
    if (handle.index >= bt.slotCapacity || bt.generations[handle.index].load(std::memory_order::acquire) != handle.generation) {
        return;
    }
    Physics::Command cmd {};
    cmd.type                = Physics::CommandType::AddImpulse;
    cmd.payload.setVelocity = Physics::SetVelocityPayload {
        .bodyID = handle,
        .vx     = impulse.x,
        .vy     = impulse.y,
        .vz     = impulse.z,
    };
    _impl->world.mailbox.Enqueue(std::move(cmd));
}

void PhysicsContext::AddRadialImpulse(ZHLN::DVec3 center, float radius, float maxImpulse) {
    const std::vector<Physics::BodyID> overlapped = OverlapSphere(center, radius);

    for (const Physics::BodyID physID: overlapped) {
        const auto bodyPos = BodyPosition(physID);
        if (!bodyPos) {
            continue;
        }

        const auto  diff    = *bodyPos - center;
        const auto  dist    = static_cast<float>(diff.Length());
        const float falloff = 1.0f - std::clamp(dist / radius, 0.0f, 1.0f);

        if (dist > 1e-4f && falloff > 0.01f) {
            const auto impulseDir = (diff / static_cast<double>(dist)).Cast<float>() + FVec3 {0.0f, 0.35f, 0.0f};
            const auto impulse    = impulseDir.Normalized() * (maxImpulse * falloff * falloff);
            if (const auto dynamic = AsDynamic(physID)) {
                AddImpulse(dynamic, impulse);
            }
        }
    }
}

void PhysicsContext::ClearContactEvents() noexcept {
    _impl->world.contactCount.store(0u, std::memory_order::relaxed);
}

auto PhysicsContext::GetContactEvents() const -> std::pair<const Physics::RawContactRecord*, size_t> {
    const auto&  world = _impl->world;
    const size_t count = std::min(world.contactCount.load(std::memory_order::acquire), world.contactCapacity);
    return {world.contactBuffer.data(), count};
}

auto PhysicsContext::CopyContactEvents(Physics::ContactEvent* outEvents, uint32_t capacity) const noexcept -> uint32_t {
    const auto [raw, count] = GetContactEvents();
    const uint32_t total    = static_cast<uint32_t>(count);
    if (outEvents != nullptr && capacity > 0U && total > 0U) {
        const uint32_t n = std::min(total, capacity);
        for (uint32_t i = 0; i < n; ++i) {
            const Physics::RawContactRecord& src = raw[i];
            outEvents[i] = Physics::ContactEvent {
                .body1         = src.body1,
                .body2         = src.body2,
                .contactPoint  = {static_cast<double>(src.px), static_cast<double>(src.py), static_cast<double>(src.pz)},
                .contactNormal = {src.nx, src.ny, src.nz},
                .impulse       = src.impulse,
                .type          = src.type,
                .isSensor      = (src.flags & Physics::kContactFlagSensor) != 0u,
            };
        }
    }
    return total;
}

auto PhysicsContext::CopySensorContactEvents(Physics::ContactEvent* outEvents, uint32_t capacity) const noexcept -> uint32_t {
    const auto [raw, count] = GetContactEvents();
    const bool writeOutput  = (outEvents != nullptr && capacity > 0U);
    uint32_t   sensorTotal  = 0U;
    for (size_t i = 0; i < count; ++i) {
        const Physics::RawContactRecord& src = raw[i];
        if ((src.flags & Physics::kContactFlagSensor) == 0u) {
            continue;
        }
        if (writeOutput && sensorTotal < capacity) {
            outEvents[sensorTotal] = Physics::ContactEvent {
                .body1         = src.body1,
                .body2         = src.body2,
                .contactPoint  = {static_cast<double>(src.px), static_cast<double>(src.py), static_cast<double>(src.pz)},
                .contactNormal = {src.nx, src.ny, src.nz},
                .impulse       = src.impulse,
                .type          = src.type,
                .isSensor      = true,
            };
        }
        ++sensorTotal;
    }
    return sensorTotal;
}

auto PhysicsContext::GetInternalSystem() noexcept -> JPH::PhysicsSystem& {
    return _impl->physicsSystem;
}

auto PhysicsContext::GetInternalSystem() const noexcept -> const JPH::PhysicsSystem& {
    return _impl->physicsSystem;
}

auto PhysicsContext::GetInternalWorld() noexcept -> Physics::PhysicsWorld& {
    return _impl->world;
}

auto PhysicsContext::GetInternalWorld() const noexcept -> const Physics::PhysicsWorld& {
    return _impl->world;
}

} // namespace ZHLN
