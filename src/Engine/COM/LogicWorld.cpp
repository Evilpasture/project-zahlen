// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#include <Engine/Hierarchy.hpp>
#include <Zahlen/Engine/ComponentWalk.hpp>
#include <Zahlen/COM/IEntityLifecycle.hpp>
#include <Zahlen/COM/IEventBus.hpp>
#include <Zahlen/COM/IServiceRegistry.hpp>
#include <Zahlen/COM/ISystemScheduler.hpp>
#include <Zahlen/COM/ITaskSystem.hpp>
#include <Zahlen/COM/LogicWorldFactory.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <Zahlen/Core/Reflection/Class.hpp>
#include <Zahlen/Engine/SceneResources.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include "EntityLifecycleList.hpp"
#include "EventBusAdapter.hpp"
#include "LogBridge.hpp"
#include "ServiceRegistry.hpp"
#include "SimulationTriggerBridge.hpp"
#include "SystemSchedulerAdapter.hpp"
#include "TaskSystemAdapter.hpp"
#include <ECS/ECS.hpp>
#include <Engine/PublishedComponents.hpp>
#include <Engine/SceneResources.hpp>
#include <Engine/World.hpp>
#include <Physics/Physics.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <new>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <Core/ErrorBridge.hpp>
namespace ZHLN::COM {
static_assert(AuditInterfaceABI<ILogicWorld>());
namespace {

[[nodiscard]] constexpr auto SafeView(StringView sv) noexcept -> std::string_view {
    if (sv.data() == nullptr || sv.size() == 0) {
        return {};
    }
    return {sv.data(), sv.size()};
}

template <typename T>
inline constexpr bool kRenderOnlyComponent =
    std::is_same_v<T, Components::EnvironmentSunTagComponent> ||
    std::is_same_v<T, Components::EnvironmentMapComponent> ||
    std::is_same_v<T, Components::DecalComponent> ||
    std::is_same_v<T, Components::CSGCutterComponent> ||
    std::is_same_v<T, Components::ParticleEmitterComponent> ||
    std::is_same_v<T, Components::MeshParticleEmitterComponent> ||
    std::is_same_v<T, Components::VolumetricFogComponent> ||
    std::is_same_v<T, Components::VolumetricVolumeComponent>;

void PublishLogicComponents(World& world, ECS::Registry& registry) {
    ForEachComponent([&]<typename T>() {
        if constexpr (kRenderOnlyComponent<T>) {
            registry.ReserveTypedSlot<T>();
        } else {
            PublishComponent<T>(registry);
        }
    });
    BindRetireHooks<
        Components::StaticBodyComponent,
        Components::SensorComponent,
        Components::KinematicBodyComponent,
        Components::DynamicBodyComponent,
        Components::CharacterBodyComponent,
        Components::RagdollComponent>(registry, world);
}

// Parses and validates one shape node of a creation chain into `built`.
// Exactly one shape node must succeed across the whole chain (checked by the
// caller). CollisionShapeID presence in ShapeCache is checked after dispatch.
template <typename NodeT>
[[nodiscard]] auto ParseShapeNode(const NodeT& node, std::optional<Physics::ShapeVariant>& built) -> Result<void> {
    if constexpr (std::is_same_v<NodeT, Physics::Box>) {
        if (node.halfExtents.x <= 0.0F || node.halfExtents.y <= 0.0F || node.halfExtents.z <= 0.0F) {
            return Error::InvalidArgument;
        }
        built = node;
    } else if constexpr (std::is_same_v<NodeT, Physics::Sphere>) {
        if (node.radius <= 0.0F) return Error::InvalidArgument;
        built = node;
    } else if constexpr (std::is_same_v<NodeT, Physics::Capsule>) {
        if (node.halfHeight <= 0.0F || node.radius <= 0.0F) return Error::InvalidArgument;
        built = node;
    } else if constexpr (std::is_same_v<NodeT, Physics::Cylinder>) {
        if (node.halfHeight <= 0.0F || node.radius <= 0.0F) return Error::InvalidArgument;
        built = node;
    } else if constexpr (std::is_same_v<NodeT, Physics::Plane>) {
        built = node;
    } else if constexpr (std::is_same_v<NodeT, Physics::TriangleMesh>) {
        if (node.vertices.size() < 3U || node.indices.size() < 3U || (node.indices.size() % 3U) != 0U) {
            return Error::InvalidArgument;
        }
        for (const uint32_t index: node.indices) {
            if (index >= node.vertices.size()) return Error::InvalidArgument;
        }
        built = node;
    } else if constexpr (std::is_same_v<NodeT, Physics::CollisionShapeID>) {
        if (!node.IsValid()) return Error::InvalidArgument;
        built = node;
    } else if constexpr (std::is_same_v<NodeT, Physics::HeightField>) {
        if (node.sampleCount < 2U || node.worldSize <= 0.0F) return Error::InvalidArgument;
        const size_t totalSamples = static_cast<size_t>(node.sampleCount) * node.sampleCount;
        if (node.heights.size() < totalSamples) return Error::InvalidArgument;
        built = node;
    } else if constexpr (std::is_same_v<NodeT, Physics::Compound>) {
        // Children are validated by the caller's role policy
        // (ValidateCompound at the dispatch visit), not here: this parser
        // only knows the node arrived as a Compound.
        built = node;
    }
    return Success;
}

[[nodiscard]] auto VerifyCompoundMeshShapes(
    const Physics::Compound& compound, const PhysicsContext& physics, uint32_t depth = 0U
) noexcept -> Result<void> {
    if (depth >= Physics::kMaxCompoundDepth) return Error::InvalidArgument;
    for (size_t index = 0; index < compound.children.size(); ++index) {
        Result<void> childRes = Success;
        (void)Physics::VisitCompoundChild<Physics::CollisionShapeID, Physics::Compound>(
            compound.children[index], [&]<typename S>(const Physics::Placed<S>& child) {
                if constexpr (std::is_same_v<S, Physics::CollisionShapeID>) {
                    if (!physics.HasTriangleMeshShape(child.shape)) {
                        childRes = Error::AssetNotCached;
                    }
                } else if constexpr (std::is_same_v<S, Physics::Compound>) {
                    childRes = VerifyCompoundMeshShapes(child.shape, physics, depth + 1U);
                }
            });
        if (!childRes.HasValue()) return childRes;
    }
    return Success;
}

[[nodiscard]] auto ParseConvexShapeChain(const ChainInNode* shapeChain) noexcept -> Result<Physics::ConvexShapeVariant> {
    if (shapeChain == nullptr) return Error::NullArgument;

    uint32_t                                   shapeNodeCount = 0;
    std::optional<Physics::ConvexShapeVariant> built;

    const Result<void> chainRes = DispatchInChain<Physics::Box, Physics::Sphere, Physics::Capsule, Physics::Cylinder>(
        shapeChain, [&]<typename NodeT>(const NodeT& node) -> Result<void> {
            ++shapeNodeCount;
            if constexpr (std::is_same_v<NodeT, Physics::Box>) {
                if (!(node.halfExtents.x > 0.0F) || !(node.halfExtents.y > 0.0F) || !(node.halfExtents.z > 0.0F) ||
                    !std::isfinite(node.halfExtents.x) || !std::isfinite(node.halfExtents.y) ||
                    !std::isfinite(node.halfExtents.z)) {
                    return Error::InvalidArgument;
                }
                built = node;
            } else if constexpr (std::is_same_v<NodeT, Physics::Sphere>) {
                if (!(node.radius > 0.0F) || !std::isfinite(node.radius)) return Error::InvalidArgument;
                built = node;
            } else if constexpr (std::is_same_v<NodeT, Physics::Capsule> || std::is_same_v<NodeT, Physics::Cylinder>) {
                if (!(node.halfHeight > 0.0F) || !(node.radius > 0.0F) ||
                    !std::isfinite(node.halfHeight) || !std::isfinite(node.radius)) {
                    return Error::InvalidArgument;
                }
                built = node;
            }
            return Success;
        });
    if (!chainRes.HasValue()) return ToComError(chainRes.Error());
    if (shapeNodeCount != 1U || !built.has_value()) return Error::InvalidArgument;
    return *built;
}

[[nodiscard]] auto ParseConstraintChain(const ChainInNode* constraintChain) noexcept -> Result<Physics::ConstraintVariant> {
    if (constraintChain == nullptr) return Error::NullArgument;

    uint32_t                                  nodeCount = 0;
    std::optional<Physics::ConstraintVariant> built;

    const Result<void> chainRes = DispatchInChain<
        Physics::FixedConstraint, Physics::PointConstraint, Physics::DistanceConstraint,
        Physics::HingeConstraint, Physics::SliderConstraint, Physics::ConeConstraint>(
        constraintChain, [&]<typename NodeT>(const NodeT& node) -> Result<void> {
            ++nodeCount;
            if constexpr (std::is_same_v<NodeT, Physics::DistanceConstraint>) {
                if (node.minDistance < 0.0F || node.maxDistance < node.minDistance ||
                    !std::isfinite(node.minDistance) || !std::isfinite(node.maxDistance)) {
                    return Error::InvalidArgument;
                }
            } else if constexpr (std::is_same_v<NodeT, Physics::HingeConstraint>) {
                if (node.limits.HasValue() && (node.limits->min.value > node.limits->max.value ||
                                               !std::isfinite(node.limits->min.value) || !std::isfinite(node.limits->max.value))) {
                    return Error::InvalidArgument;
                }
            } else if constexpr (std::is_same_v<NodeT, Physics::SliderConstraint>) {
                if (node.limits.HasValue() && (node.limits->min > node.limits->max ||
                                               !std::isfinite(node.limits->min) || !std::isfinite(node.limits->max))) {
                    return Error::InvalidArgument;
                }
            } else if constexpr (std::is_same_v<NodeT, Physics::ConeConstraint>) {
                if (node.halfAngle.value < 0.0F || !std::isfinite(node.halfAngle.value)) {
                    return Error::InvalidArgument;
                }
            }
            built = node;
            return Success;
        });
    if (!chainRes.HasValue()) return ToComError(chainRes.Error());
    if (nodeCount != 1U || !built.has_value()) return Error::InvalidArgument;
    return *built;
}

} // namespace
class LogicWorld final: public Implements<LogicWorld, ILogicWorld, IEntities, IEntityLifecycle, ISimulation> {
  public:
    LogicWorld(
        std::unique_ptr<World>      world,
        PhysicsConfig               config,
        Ref<ILogger>                logger,
        Ref<IServiceRegistry>       services,
        Ref<EventBusAdapter>        events,
        Ref<SystemSchedulerAdapter> scheduler
    ) noexcept
        : m_logger(std::move(logger))
        , m_world(std::move(world))
        , m_config(config)
        , m_services(std::move(services))
        , m_events(std::move(events))
        , m_scheduler(std::move(scheduler))
        , m_tasks(Ref<ITaskSystem>::Adopt(new (std::nothrow) TaskSystemAdapter())) {
        // Standalone worlds (no engine around them) contribute their hub as
        // the ambient sink. Spawned inside a running engine the sink is
        // already the engine's -- installing ours would silently divert
        // every ambient line (including test capture and fidelity harnesses)
        // for as long as this world lives, so leave it alone.
        if (ZHLN::GetLogSink().write == nullptr) {
            m_previousSink  = ZHLN::GetLogSink();
            ZHLN::SetLogSink(ZHLN::LogBridge::ToSink(m_logger.Get()));
            m_installedSink = true;
        }
        PublishLogicComponents(*m_world, Registry());
    }
    [[nodiscard]] void* QueryInterface(InterfaceID id) noexcept override {
        if (id == InterfaceIdOf<IServiceRegistry>() && m_services) {
            m_services->AddRef();
            return m_services.Get();
        }
        if (id == InterfaceIdOf<IEventBus>() && m_events) {
            m_events->AddRef();
            return static_cast<IEventBus*>(m_events.Get());
        }
        if (id == InterfaceIdOf<ISystemScheduler>() && m_scheduler) {
            m_scheduler->AddRef();
            return static_cast<ISystemScheduler*>(m_scheduler.Get());
        }
        if (id == InterfaceIdOf<ITaskSystem>() && m_tasks) {
            m_tasks->AddRef();
            return m_tasks.Get();
        }
        return Implements::QueryInterface(id);
    }
    // A logic world hosts fewer capabilities than a full engine -- there is no
    // graphics device, no window, no audio device and no profiler -- and says so
    // by returning nullptr for them rather than handing back a stub.
    [[nodiscard]] void* Borrow(InterfaceID id) const noexcept override {
        if (id == InterfaceIdOf<ILogger>()) {
            return m_logger.Get();
        }
        if (id == InterfaceIdOf<IServiceRegistry>()) {
            return m_services.Get();
        }
        if (id == InterfaceIdOf<IEventBus>()) {
            return static_cast<IEventBus*>(m_events.Get());
        }
        if (id == InterfaceIdOf<ISystemScheduler>()) {
            return static_cast<ISystemScheduler*>(m_scheduler.Get());
        }
        if (id == InterfaceIdOf<ITaskSystem>()) {
            return m_tasks.Get();
        }
        return this->BorrowDispatch(id);
    }
    LogicWorldInfo GetInfo() const noexcept override {
        return LogicWorldInfo {
            .physics             = m_config,
            .activePhysicsBodies = m_world->GetPhysics().GetActiveBodyCount(),
        };
    }
    Result<void> Advance(float dt) noexcept override {
        if (!std::isfinite(dt) || dt <= 0.0f)
            return Error::InvalidArgument;
        m_world->Advance(dt);
        return Success;
    }
    void Flush() noexcept override {
        m_world->ProcessPendingDestroy();
    }
    void Clear() noexcept override {
        m_world->ClearScene();
    }
    // --- IEntityLifecycle ---
    Result<uint64_t> AddCleanupCallback(EntityCleanupCallback callback, void* userdata) noexcept override {
        return AddEntityCleanupCallback(*m_world, m_cleanupListeners, callback, userdata);
    }
    void RemoveCleanupCallback(uint64_t token) noexcept override {
        RemoveEntityCleanupCallback(m_cleanupListeners, token);
    }
    // --- IEntities ---
    Entity CreateEntity() noexcept override {
        return Registry().Create();
    }
    void Despawn(Entity e) noexcept override {
        DespawnEntity(Registry(), e);
    }
    bool IsAlive(Entity e) const noexcept override {
        return Registry().IsAlive(e);
    }
    bool IsEngineComponent(StringView name) const noexcept override {
        return Registry().IsPublishedComponent(SafeView(name));
    }
    void* Attach(Entity e, StringView name, uint32_t size, uint32_t alignment, uint64_t layoutHash) noexcept override {
        return Registry().AttachRaw(e, SafeView(name), size, alignment, layoutHash);
    }
    void* AttachValue(Entity e, StringView name, const void* value, uint32_t size, uint32_t alignment, uint64_t layoutHash) noexcept override {
        return Registry().AttachValueRaw(e, SafeView(name), value, size, alignment, layoutHash);
    }
    bool Detach(Entity e, StringView name) noexcept override {
        return Registry().DetachRaw(e, SafeView(name));
    }
    void* Get(Entity e, StringView name) const noexcept override {
        return Registry().GetRaw(e, SafeView(name));
    }
    IArrayView<Entity>* ListEntitiesWith(StringView name) const noexcept override {
        const auto matching = Registry().EntitiesWithRaw(SafeView(name));
        return MakeArrayViewCopy<Entity>(matching);
    }
    Result<ComponentSlice> Slice(
        StringView name, uint32_t size, uint32_t alignment, uint64_t layoutHash, bool writable
    ) const noexcept override {
        const ECS::RawSliceResult raw = Registry().SliceRaw(SafeView(name), size, alignment, layoutHash, writable);
        switch (raw.status) {
            case ECS::RawSlotStatus::Ok:
                return raw.slice;
            case ECS::RawSlotStatus::LayoutMismatch:
                return Error::LayoutMismatch;
            case ECS::RawSlotStatus::NotAccessible:
            case ECS::RawSlotStatus::InvalidArgument:
            default:
                return Error::InvalidArgument;
        }
    }
    // ------------------------------------------------------------ ISimulation
    [[nodiscard]] Result<Physics::CollisionShapeID> CreateTriangleMeshShape(
        Span<const FVec3> vertices, Span<const uint32_t> indices
    ) noexcept override {
        if ((vertices.size() > 0 && vertices.data() == nullptr) || (indices.size() > 0 && indices.data() == nullptr)) {
            return Error::NullArgument;
        }
        const auto id = Sim().CreateTriangleMeshShape(
            std::span<const FVec3>(vertices.data(), vertices.size()),
            std::span<const uint32_t>(indices.data(), indices.size())
        );
        if (!id.IsValid()) {
            return Error::InvalidArgument;
        }
        return id;
    }
    [[nodiscard]] bool HasTriangleMeshShape(Physics::CollisionShapeID id) const noexcept override {
        return Sim().HasTriangleMeshShape(id);
    }
    void DestroyTriangleMeshShape(Physics::CollisionShapeID id) noexcept override {
        Sim().DestroyTriangleMeshShape(id);
    }

    [[nodiscard]] Option<Physics::RaycastResult> Raycast(DVec3 origin, FVec3 direction, float maxDistance, Physics::BodyID ignore) const noexcept override {
        const auto found = Sim().Raycast(origin, direction, maxDistance, ignore);
        return found ? Option<Physics::RaycastResult>(*found) : Option<Physics::RaycastResult>(std::nullopt);
    }

    [[nodiscard]] Result<Option<Physics::ShapeCastResult>> Shapecast(
        const ChainInNode* shapeChain, DVec3 position, Quat rotation, FVec3 direction, float maxDistance,
        Physics::BodyID ignore
    ) const noexcept override {
        const auto parsed = ParseConvexShapeChain(shapeChain);
        if (!parsed.HasValue()) return ToComError(parsed.Error());
        if (!(maxDistance > 0.0F) || !std::isfinite(maxDistance)) return Error::InvalidArgument;
        const auto found = Sim().ShapecastVariant(parsed.Value(), position, rotation, direction, maxDistance, ignore);
        return found ? Option<Physics::ShapeCastResult>(*found) : Option<Physics::ShapeCastResult>(std::nullopt);
    }

    [[nodiscard]] IArrayView<Physics::BodyID>* QueryBodiesInSphere(DVec3 center, float radius) const noexcept override {
        return MakeArrayView<Physics::BodyID>(Sim().OverlapSphere(center, radius));
    }

    [[nodiscard]] Result<IArrayView<Physics::BodyID>*> Overlap(
        const ChainInNode* shapeChain, DVec3 position, Quat rotation
    ) const noexcept override {
        const auto parsed = ParseConvexShapeChain(shapeChain);
        if (!parsed.HasValue()) return ToComError(parsed.Error());
        return MakeArrayView<Physics::BodyID>(Sim().OverlapVariant(parsed.Value(), position, rotation));
    }

    [[nodiscard]] Option<DVec3> BodyPosition(Physics::BodyID body) const noexcept override {
        const std::optional<DVec3> found = Sim().BodyPosition(body);
        if (!found.has_value())
            return std::nullopt;
        return *found;
    }

    [[nodiscard]] Option<Physics::BodyStateSnapshot> BodyState(Physics::BodyID body) const noexcept override {
        const auto found = Sim().BodyState(body);
        return found ? Option<Physics::BodyStateSnapshot>(*found) : Option<Physics::BodyStateSnapshot>(std::nullopt);
    }

    [[nodiscard]] Option<FVec3> BodyLinearVelocity(Physics::BodyID body) const noexcept override {
        const std::optional<FVec3> found = Sim().BodyLinearVelocity(body);
        if (!found.has_value())
            return std::nullopt;
        return *found;
    }

    [[nodiscard]] FVec3 CharacterVelocity(Physics::CharacterID body) const noexcept override {
        return Sim().CharacterVelocity(body);
    }

    [[nodiscard]] bool IsCharacterOnGround(Physics::CharacterID body) const noexcept override {
        return Sim().IsCharacterOnGround(body);
    }

    [[nodiscard]] bool IsBodyDynamic(Physics::BodyID body) const noexcept override {
        return Sim().IsBodyDynamic(body);
    }

    [[nodiscard]] Physics::DynamicBodyID AsDynamic(Physics::BodyID body) const noexcept override {
        return Sim().AsDynamic(body);
    }

    [[nodiscard]] Physics::KinematicBodyID AsKinematic(Physics::BodyID body) const noexcept override {
        return Sim().AsKinematic(body);
    }

    [[nodiscard]] Physics::CharacterID AsCharacter(Physics::BodyID body) const noexcept override {
        return Sim().AsCharacter(body);
    }

    void AddImpulse(Physics::DynamicBodyID body, FVec3 impulse) noexcept override {
        Sim().AddImpulse(body, impulse);
    }

    void SetVelocity(Physics::DynamicBodyID body, FVec3 velocity) noexcept override {
        Sim().SetVelocity(body, velocity);
    }

    void SetVelocity(Physics::CharacterID body, FVec3 velocity) noexcept override {
        Sim().SetVelocity(body, velocity);
    }

    void SetPose(Physics::KinematicBodyID body, DVec3 position, Quat rotation) noexcept override {
        Sim().SetPose(body, position, rotation);
    }

    void SetPose(Physics::CharacterID body, DVec3 position) noexcept override {
        Sim().SetPose(body, position);
    }

    Result<Physics::ConstraintID> CreateConstraint(
        Physics::BodyID body1, Physics::BodyID body2, const ChainInNode* constraintChain
    ) noexcept override {
        const auto parsed = ParseConstraintChain(constraintChain);
        if (!parsed.HasValue()) return ToComError(parsed.Error());
        if (body1 == Physics::BodyID {} || body2 == Physics::BodyID {} || body1 == body2) {
            return Error::InvalidArgument;
        }
        const auto created = Sim().CreateConstraintVariant(body1, body2, parsed.Value());
        if (created == Physics::ConstraintID {}) return Error::InvalidArgument;
        return created;
    }

    void SetTargetAngle(Physics::HingeConstraintID constraint, RadF angle) noexcept override {
        Sim().SetTargetAngle(constraint, angle);
    }

    void SetTargetPosition(Physics::SliderConstraintID constraint, float position) noexcept override {
        Sim().SetTargetPosition(constraint, position);
    }

    void SetCollisionFilter(Physics::BodyID body, Physics::CollisionFilter filter) noexcept override {
        Sim().SetCollisionFilter(body, filter);
    }

    Physics::PhysicsMaterialID RegisterMaterial(Physics::SurfaceMaterial material) noexcept override {
        return Sim().RegisterMaterial(material);
    }

    [[nodiscard]] float CharacterGroundOffset(Physics::CharacterID body) const noexcept override {
        return Sim().GetCharacterGroundOffset(body);
    }
    void QueueKinematicPose(uint32_t jointOffset, Span<const Mat4x4> modelJoints) noexcept override {
        if (modelJoints.data() != nullptr && modelJoints.size() > 0) {
            m_world->PushKinematicPose(jointOffset, std::span<const Mat4x4>(modelJoints));
        }
    }

    void DestroyBody(Physics::BodyID body) noexcept override {
        Sim().DestroyBody(body);
    }

    void DestroyBodies(Span<const Physics::BodyID> bodies) noexcept override {
        Sim().DestroyBodies(std::span<const Physics::BodyID>(bodies));
    }

    void DestroyRagdolls(Span<const Physics::RagdollID> ragdolls) noexcept override {
        Sim().DestroyRagdolls(std::span<const Physics::RagdollID>(ragdolls));
    }

    void ClearMeshShapeCache() noexcept override {
        Sim().ClearMeshShapeCache();
    }

    void Step(float deltaTime) noexcept override {
        Sim().ClearContactEvents();
        Sim().Step(deltaTime);
    }

    Result<Physics::StaticBodyID> CreateStaticBody(const ChainInNode* shapeChain) noexcept override {
        if (shapeChain == nullptr) return Error::NullArgument;

        Physics::Pose                        pose {};
        Physics::BodyModifiers               mods {};
        uint32_t                             shapeNodeCount = 0;
        std::optional<Physics::ShapeVariant> builtShape;

        const Result<void> chainRes = DispatchInChain<
            Physics::Box, Physics::Sphere, Physics::Capsule, Physics::Cylinder, Physics::Plane, Physics::TriangleMesh,
            Physics::CollisionShapeID, Physics::HeightField, Physics::Compound, Physics::Pose,
            Physics::SurfaceMaterial, Physics::PhysicsMaterialID, Physics::CollisionFilter, Physics::MovingBroadphase,
            Physics::Sensor>(
            shapeChain, [&]<typename NodeT>(const NodeT& node) -> Result<void> {
                if constexpr (std::is_same_v<NodeT, Physics::Pose>) {
                    pose = node;
                } else if constexpr (std::is_same_v<NodeT, Physics::SurfaceMaterial>) {
                    if (mods.hasMaterialID) return Error::DuplicateExtension;
                    mods.surface    = node;
                    mods.hasSurface = true;
                } else if constexpr (std::is_same_v<NodeT, Physics::PhysicsMaterialID>) {
                    if (mods.hasSurface) return Error::DuplicateExtension;
                    mods.materialID    = node;
                    mods.hasMaterialID = true;
                } else if constexpr (std::is_same_v<NodeT, Physics::CollisionFilter>) {
                    mods.filter = node;
                } else if constexpr (std::is_same_v<NodeT, Physics::MovingBroadphase>) {
                    mods.movingBroadphase = true;
                } else if constexpr (std::is_same_v<NodeT, Physics::Sensor>) {
                    mods.isSensor           = true;
                    mods.detectStaticBodies = node.detectStaticBodies;
                } else {
                    ++shapeNodeCount;
                    return ParseShapeNode(node, builtShape);
                }
                return Success;
            });
        if (!chainRes.HasValue()) return ToComError(chainRes.Error());
        if (shapeNodeCount != 1U || !builtShape.has_value()) return Error::InvalidArgument;
        if (auto* meshShape = std::get_if<Physics::CollisionShapeID>(&*builtShape); meshShape != nullptr &&
            !Sim().HasTriangleMeshShape(*meshShape)) {
            return Error::AssetNotCached;
        }

        return std::visit(
            [&]<typename S>(const S& shape) -> Result<Physics::StaticBodyID> {
                if constexpr (Physics::StaticShape<S>) {
                    if constexpr (std::is_same_v<S, Physics::Compound>) {
                        if (!Physics::ValidateCompound<Physics::Box, Physics::Sphere, Physics::Capsule,
                                                      Physics::Cylinder, Physics::Plane, Physics::TriangleMesh,
                                                      Physics::CollisionShapeID, Physics::Compound>(shape)) {
                            return Error::InvalidArgument;
                        }
                        const auto assetCheck = VerifyCompoundMeshShapes(shape, Sim());
                        if (!assetCheck.HasValue()) return ToComError(assetCheck.Error());
                    }
                    const auto created = Sim().CreateStaticBody(shape, pose, mods);
                    if (created == Physics::StaticBodyID {}) return Error::InvalidArgument;
                    return created;
                } else {
                    return Error::InvalidArgument;
                }
            },
            *builtShape
        );
    }

    Result<Physics::KinematicBodyID> CreateKinematicBody(const ChainInNode* shapeChain) noexcept override {
        if (shapeChain == nullptr) return Error::NullArgument;

        Physics::Pose                        pose {};
        Physics::BodyModifiers               mods {};
        uint32_t                             shapeNodeCount = 0;
        std::optional<Physics::ShapeVariant> builtShape;

        const Result<void> chainRes = DispatchInChain<
            Physics::Box, Physics::Sphere, Physics::Capsule, Physics::Cylinder, Physics::Compound,
            Physics::Pose, Physics::SurfaceMaterial, Physics::PhysicsMaterialID, Physics::CollisionFilter,
            Physics::Sensor>(
            shapeChain, [&]<typename NodeT>(const NodeT& node) -> Result<void> {
                if constexpr (std::is_same_v<NodeT, Physics::Pose>) {
                    pose = node;
                } else if constexpr (std::is_same_v<NodeT, Physics::SurfaceMaterial>) {
                    if (mods.hasMaterialID) return Error::DuplicateExtension;
                    mods.surface    = node;
                    mods.hasSurface = true;
                } else if constexpr (std::is_same_v<NodeT, Physics::PhysicsMaterialID>) {
                    if (mods.hasSurface) return Error::DuplicateExtension;
                    mods.materialID    = node;
                    mods.hasMaterialID = true;
                } else if constexpr (std::is_same_v<NodeT, Physics::CollisionFilter>) {
                    mods.filter = node;
                } else if constexpr (std::is_same_v<NodeT, Physics::Sensor>) {
                    mods.isSensor           = true;
                    mods.detectStaticBodies = node.detectStaticBodies;
                } else {
                    ++shapeNodeCount;
                    return ParseShapeNode(node, builtShape);
                }
                return Success;
            });
        if (!chainRes.HasValue()) return ToComError(chainRes.Error());
        if (shapeNodeCount != 1U || !builtShape.has_value()) return Error::InvalidArgument;

        return std::visit(
            [&]<typename S>(const S& shape) -> Result<Physics::KinematicBodyID> {
                if constexpr (Physics::DynamicShape<S>) {
                    if constexpr (std::is_same_v<S, Physics::Compound>) {
                        if (!Physics::ValidateCompound<Physics::Box, Physics::Sphere, Physics::Capsule,
                                                      Physics::Cylinder, Physics::Compound>(shape)) {
                            return Error::InvalidArgument;
                        }
                    }
                    const auto created = Sim().CreateKinematicBody(shape, pose, mods);
                    if (created == Physics::KinematicBodyID {}) return Error::InvalidArgument;
                    return created;
                } else {
                    return Error::InvalidArgument;
                }
            },
            *builtShape
        );
    }

    Result<Physics::DynamicBodyID> CreateDynamicBody(const ChainInNode* shapeChain) noexcept override {
        if (shapeChain == nullptr) return Error::NullArgument;

        Physics::Pose                        pose {};
        Physics::DynamicMotion               motion {};
        Physics::BodyModifiers               mods {};
        uint32_t                             shapeNodeCount = 0;
        std::optional<Physics::ShapeVariant> builtShape;

        const Result<void> chainRes = DispatchInChain<
            Physics::Box, Physics::Sphere, Physics::Capsule, Physics::Cylinder, Physics::Compound,
            Physics::Pose, Physics::DynamicMotion, Physics::SurfaceMaterial, Physics::PhysicsMaterialID,
            Physics::CollisionFilter, Physics::Sensor>(
            shapeChain, [&]<typename NodeT>(const NodeT& node) -> Result<void> {
                if constexpr (std::is_same_v<NodeT, Physics::Pose>) {
                    pose = node;
                } else if constexpr (std::is_same_v<NodeT, Physics::DynamicMotion>) {
                    motion = node;
                } else if constexpr (std::is_same_v<NodeT, Physics::SurfaceMaterial>) {
                    if (mods.hasMaterialID) return Error::DuplicateExtension;
                    mods.surface    = node;
                    mods.hasSurface = true;
                } else if constexpr (std::is_same_v<NodeT, Physics::PhysicsMaterialID>) {
                    if (mods.hasSurface) return Error::DuplicateExtension;
                    mods.materialID    = node;
                    mods.hasMaterialID = true;
                } else if constexpr (std::is_same_v<NodeT, Physics::CollisionFilter>) {
                    mods.filter = node;
                } else if constexpr (std::is_same_v<NodeT, Physics::Sensor>) {
                    mods.isSensor           = true;
                    mods.detectStaticBodies = node.detectStaticBodies;
                } else {
                    ++shapeNodeCount;
                    return ParseShapeNode(node, builtShape);
                }
                return Success;
            });
        if (!chainRes.HasValue()) return ToComError(chainRes.Error());
        if (shapeNodeCount != 1U || !builtShape.has_value()) return Error::InvalidArgument;

        return std::visit(
            [&]<typename S>(const S& shape) -> Result<Physics::DynamicBodyID> {
                if constexpr (Physics::DynamicShape<S>) {
                    if constexpr (std::is_same_v<S, Physics::Compound>) {
                        if (!Physics::ValidateCompound<Physics::Box, Physics::Sphere, Physics::Capsule,
                                                      Physics::Cylinder, Physics::Compound>(shape)) {
                            return Error::InvalidArgument;
                        }
                    }
                    const auto created = Sim().CreateDynamicBody(shape, pose, motion, mods);
                    if (created == Physics::DynamicBodyID {}) return Error::InvalidArgument;
                    return created;
                } else {
                    return Error::InvalidArgument;
                }
            },
            *builtShape
        );
    }

    Result<Physics::CharacterID> CreateCharacter(const ChainInNode* shapeChain) noexcept override {
        if (shapeChain == nullptr) {
            // Historical default: capsule hull at the origin.
            const auto created = Sim().CreateCharacter(
                Physics::Capsule {.halfHeight = 0.5F, .radius = 0.3F}, Physics::CharacterBody {}, Physics::BodyModifiers {});
            if (created == Physics::CharacterID {}) return Error::InvalidArgument;
            return created;
        }

        Physics::CharacterBody               role {};
        Physics::BodyModifiers               mods {};
        bool                                 sawPose        = false;
        bool                                 sawCharBody    = false;
        uint32_t                             shapeNodeCount = 0;
        std::optional<Physics::ShapeVariant> builtShape;

        const Result<void> chainRes =
            DispatchInChain<Physics::Box, Physics::Sphere, Physics::Capsule, Physics::Cylinder, Physics::Compound,
                            Physics::Pose, Physics::CharacterBody, Physics::CollisionFilter>(
                shapeChain, [&]<typename NodeT>(const NodeT& node) -> Result<void> {
                    if constexpr (std::is_same_v<NodeT, Physics::Pose>) {
                        if (sawCharBody) return Error::DuplicateExtension;
                        sawPose       = true;
                        role.position = node.position;
                    } else if constexpr (std::is_same_v<NodeT, Physics::CharacterBody>) {
                        if (sawPose) return Error::DuplicateExtension;
                        sawCharBody = true;
                        role        = node;
                    } else if constexpr (std::is_same_v<NodeT, Physics::CollisionFilter>) {
                        mods.filter = node;
                    } else {
                        ++shapeNodeCount;
                        return ParseShapeNode(node, builtShape);
                    }
                    return Success;
                });
        if (!chainRes.HasValue()) return ToComError(chainRes.Error());
        if (shapeNodeCount != 1U || !builtShape.has_value()) return Error::InvalidArgument;

        return std::visit(
            [&]<typename S>(const S& shape) -> Result<Physics::CharacterID> {
                if constexpr (Physics::CharacterShape<S>) {
                    if constexpr (std::is_same_v<S, Physics::Compound>) {
                        if (!Physics::ValidateCompound<Physics::Box, Physics::Sphere, Physics::Capsule,
                                                      Physics::Cylinder, Physics::Compound>(shape)) {
                            return Error::InvalidArgument;
                        }
                    }
                    const auto created = Sim().CreateCharacter(shape, role, mods);
                    if (created == Physics::CharacterID {}) return Error::InvalidArgument;
                    return created;
                } else {
                    return Error::InvalidArgument;
                }
            },
            *builtShape
        );
    }

    [[nodiscard]] Physics::DebugDrawData DebugGeometry(bool shapes, bool constraints, bool wireframe) noexcept override {
        return Sim().GetDebugDrawData(shapes, constraints, wireframe);
    }

    [[nodiscard]] bool IsSensor(Physics::BodyID body) const noexcept override {
        return Sim().IsSensor(body);
    }

    [[nodiscard]] Entity EntityForBody(Physics::BodyID body) const noexcept override {
        return SimulationTriggerBridge::ResolveBodyEntity(Registry(), body);
    }

    [[nodiscard]] IArrayView<Physics::ContactEvent>* ReadContactEvents() const noexcept override {
        const uint32_t count = Sim().CopyContactEvents(nullptr, 0U);
        if (count == 0U) return MakeEmptyArrayView<Physics::ContactEvent>();
        std::vector<Physics::ContactEvent> out(count);
        out.resize(Sim().CopyContactEvents(out.data(), count));
        return MakeArrayView<Physics::ContactEvent>(std::move(out));
    }

    [[nodiscard]] IArrayView<TriggerEvent>* ReadTriggerEvents() const noexcept override {
        return SimulationTriggerBridge::CollectSimulationTriggerEvents(Sim(), Registry());
    }

  private:
    friend class Implements<LogicWorld, ILogicWorld, IEntities, IEntityLifecycle, ISimulation>;
    ~LogicWorld() {
        // Release registered COM services in reverse registration order, detach
        // scheduled systems and the event bus, and drop cleanup listeners before
        // releasing scene contents and tearing down the World.
        if (m_services) {
            m_services->ClearServices();
        }
        if (m_scheduler) {
            m_scheduler->Detach();
        }
        if (m_events) {
            m_events->DetachBus();
        }
        m_cleanupListeners.reset();
        if (m_world) {
            m_world->ReleaseSceneContents();
            m_world.reset();
        }
        // Restore the sink that predates this world (usually a session's
        // hub bridge or the test capture sink) before m_logger is released.
        if (m_installedSink) {
            ZHLN::SetLogSink(m_previousSink);
        }
    }
    auto Registry() const noexcept -> ECS::Registry& {
        return m_world->GetRegistry();
    }
    auto Sim() const noexcept -> PhysicsContext& {
        return m_world->GetPhysics();
    }
    // Declared before m_world so the logger outlives every teardown log line.
    Ref<ILogger>                          m_logger;
    ZHLN::LogSink                         m_previousSink {};
    bool                                  m_installedSink = false;
    std::unique_ptr<World>                m_world;
    PhysicsConfig                         m_config;
    Ref<IServiceRegistry>                 m_services;
    Ref<EventBusAdapter>                  m_events;
    Ref<SystemSchedulerAdapter>           m_scheduler;
    Ref<ITaskSystem>                      m_tasks;
    std::shared_ptr<EntityLifecycleState> m_cleanupListeners;
};

auto CreateLogicWorld(const ChainInNode* configChain, ILogger* const callerLogger) noexcept -> Result<ILogicWorld*> {
    PhysicsConfig physics {};
    const auto read = DispatchInChain<PhysicsConfig>(
        configChain, [&]<typename Node>(const Node& node) -> Result<void> {
            physics = node;
            return Success;
        }
    );
    if (!read.HasValue())
        return ToComError(read.Error());
    if (!physics.maxBodies || !physics.maxBodyPairs || !physics.maxContactConstraints || !physics.tempAllocatorSize)
        return Error::InvalidArgument;
    // The caller lends this logger and keeps its own reference, so it is
    // verified through its own QueryInterface rather than adopted: a logger that
    // is not really an ILogger is refused here instead of being called through.
    Ref<ILogger> logger = VerifyAndRetain(callerLogger);
    if (callerLogger != nullptr && logger.Get() == nullptr)
        return Error::LayoutMismatch;
    // No registry is minted here. A logic world has no error model of its own:
    // failures are typed in the Result the caller gets back, and a host that
    // wants them logged passes the logger it already has.
    if (logger.Get() == nullptr) {
        auto made = ZHLN::CreateLogger();
        if (!made) return ToComError(made.error());
        logger = Ref<ILogger>(made->Get());
    }
    auto world = World::Create(physics, /*deferECBDestroy=*/true);
    if (!world)
        return ToComError(world.error());

    Ref<IServiceRegistry> services = CreateServiceRegistry();
    if (!services) return Error::AllocationFailed;

    Ref<EventBusAdapter> events = CreateEventBusAdapter(&(*world)->GetEventBus());
    if (!events) return Error::AllocationFailed;

    Ref<SystemSchedulerAdapter> scheduler = CreateSystemSchedulerAdapter(world->get(), nullptr, events);
    if (!scheduler) return Error::AllocationFailed;

    ILogger*                    loggerView       = logger.Get();
    IServiceRegistry*           servicesView     = services.Get();
    Ref<SystemSchedulerAdapter> schedulerContext = scheduler;

    auto* object = new (std::nothrow) LogicWorld(
        std::move(*world),
        physics,
        std::move(logger),
        std::move(services),
        std::move(events),
        std::move(scheduler)
    );
    if (!object)
        return Error::AllocationFailed;
    // A logic world has no input device and no audio device, so its systems are
    // told exactly that: the scheduler's action and audio capabilities are null.
    // A spec that names IActionReader or IAudioPost in requiredInterfaces is
    // refused at registration with MissingRequiredInterface, and a system that
    // bypasses that check and takes ActionReader or AudioPost anyway terminates
    // in Resolve() rather than running against a null pointer.
    schedulerContext->SetRunContextServices(
        nullptr,
        nullptr,
        loggerView,
        servicesView,
        static_cast<ISimulation*>(object)
    );
    return static_cast<ILogicWorld*>(object);
}
} // namespace ZHLN::COM
