// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "SystemSchedulerAdapter.hpp"

#include <Zahlen/Core/Hash.hpp>
#include <ECS/ECS.hpp>
#include <ECS/EntityCommandBuffer.hpp>
#include <ECS/SystemAccess.hpp>
#include <ECS/SystemGraph.hpp>
#include <Engine/Frame.hpp>
#include <Engine/Services.hpp>
#include <Engine/World.hpp>

#include <cstdint>
#include <memory>
#include <new>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ZHLN::COM {

namespace {

[[nodiscard]] auto ToView(StringView sv) noexcept -> std::string_view {
    if (sv.data() == nullptr || sv.size() == 0) {
        return {};
    }
    return {sv.data(), sv.size()};
}

[[nodiscard]] auto MapSlotStatus(ECS::RawSlotStatus status) noexcept -> System::Error {
    switch (status) {
        case ECS::RawSlotStatus::LayoutMismatch: return System::Error::ComponentLayoutMismatch;
        case ECS::RawSlotStatus::NotAccessible:  return System::Error::ComponentNotAccessible;
        case ECS::RawSlotStatus::InvalidArgument:
        case ECS::RawSlotStatus::Ok:
        default:                                 return System::Error::InvalidArgument;
    }
}

[[nodiscard]] auto MapDynamicStatus(ECS::DynamicAddStatus status) noexcept -> System::Error {
    switch (status) {
        case ECS::DynamicAddStatus::Busy:           return System::Error::SchedulerBusy;
        case ECS::DynamicAddStatus::DuplicateName:  return System::Error::DuplicateName;
        case ECS::DynamicAddStatus::AnchorNotFound: return System::Error::AnchorNotFound;
        case ECS::DynamicAddStatus::InvalidArgument:
        case ECS::DynamicAddStatus::Ok:
        default:                                    return System::Error::InvalidArgument;
    }
}

[[nodiscard]] auto GraphFor(
    ZHLN::World& world, SystemSchedulerAdapter::RenderGraphPtr renderGraph, System::Stage stage
) noexcept -> ECS::SystemGraphCore* {
    switch (stage) {
        case System::Stage::PrePhysics: return &world.GetPrePhysicsGraph();
        case System::Stage::FixedStep:  return &world.GetFixedStepGraph();
        case System::Stage::Update:     return &world.GetUpdateGraph();
        case System::Stage::Render:     return renderGraph;
    }
    return nullptr;
}

// Non-owning per-node command buffer facade. Bound strictly for the duration of
// one system callback invocation and unbound immediately on return so a plugin
// that retains `ctx->commands` beyond the tick observes safe no-op errors.
class NodeCommandBufferAdapter final : public Implements<NodeCommandBufferAdapter, ICommandBuffer> {
  public:
    void Bind(ECS::EntityCommandBuffer* ecb) noexcept {
        _ecb = ecb;
    }
    void Unbind() noexcept {
        _ecb = nullptr;
    }

    Entity CreateEntity() noexcept override {
        return _ecb != nullptr ? _ecb->CreateEntity() : Entity {};
    }

    void Despawn(Entity entity) noexcept override {
        if (_ecb != nullptr && entity != Entity {}) {
            _ecb->DestroyEntity(entity);
        }
    }

    Result<void> Attach(
        Entity      entity,
        StringView  typeName,
        uint32_t    size,
        uint32_t    alignment,
        uint64_t    layoutHash,
        const void* payload
    ) noexcept override {
        if (_ecb == nullptr) {
            return Error::InvalidArgument;
        }
        if (entity == Entity {}) {
            return Success;
        }
        if (payload == nullptr) {
            return Error::NullArgument;
        }
        if (!_ecb->AddComponentRaw(entity, ToView(typeName), size, alignment, layoutHash, payload)) {
            return Error::InvalidArgument;
        }
        return Success;
    }

    void Detach(Entity entity, StringView typeName) noexcept override {
        if (_ecb != nullptr && entity != Entity {}) {
            _ecb->RemoveComponentRaw(entity, ToView(typeName));
        }
    }

  private:
    ECS::EntityCommandBuffer* _ecb = nullptr;
};

struct BoundAccess {
    uint32_t stride   = 0;
    bool     writable = false;
};

} // namespace

struct SystemSchedulerAdapter::ScheduledNode {
    uint64_t                       token             = 0;
    uint64_t                       ownerTag          = 0;
    System::Stage                    stage             = System::Stage::Update;
    System::Callback               run               = nullptr;
    void*                          userdata          = nullptr;
    System::ResetCallback          reset             = nullptr;
    System::DestroyCallback        destroy           = nullptr;
    bool                           usesCommandBuffer = false;
    bool                           usesSimulation    = false;
    IEventBus*                     events            = nullptr;
    const IActionReader*           actions           = nullptr;
    IAudioPost*                    audio             = nullptr;
    ILogger*                       logger            = nullptr;
    IServiceRegistry*              services           = nullptr;
    ISimulation*                   simulation         = nullptr;
    std::vector<BoundAccess>       accesses {};
    std::vector<ComponentSlice>    slices {};
    Ref<NodeCommandBufferAdapter>  cmdAdapter {};

    ~ScheduledNode() noexcept {
        if (destroy != nullptr) {
            destroy(userdata);
        }
    }

    static void Reset(void* userdata) noexcept {
        auto* scheduled = static_cast<ScheduledNode*>(userdata);
        if (scheduled->reset != nullptr) {
            scheduled->reset(scheduled->userdata);
        }
    }

    // Projects SparseSet* pointers already cached and schema-epoch-refreshed by
    // SystemGraphCore::DispatchNode (`call->querySets`) into borrowed POD slices.
    static void FillSlices(ScheduledNode& node, ECS::SparseSet* const* querySets) noexcept {
        for (size_t i = 0; i < node.accesses.size(); ++i) {
            const BoundAccess&    acc   = node.accesses[i];
            ECS::SparseSet* const set   = (querySets != nullptr) ? querySets[i] : nullptr;
            ComponentSlice&       slice = node.slices[i];
            if (set != nullptr) {
                slice = ComponentSlice {
                    .entities       = set->GetDenseArray(),
                    .data           = set->GetDataArray(),
                    .sparse         = set->GetSparseArray(),
                    .sparseCapacity = static_cast<uint32_t>(set->SparseCapacity()),
                    .count          = static_cast<uint32_t>(set->Count()),
                    .stride         = acc.stride,
                    .readOnly       = !acc.writable,
                };
            } else {
                slice = ComponentSlice {
                    .stride   = acc.stride,
                    .readOnly = !acc.writable,
                };
            }
        }
    }

    template <typename ServicesT>
    static void Invoke(void* rawCall) noexcept {
        auto* call = static_cast<ECS::SystemCall*>(rawCall);
        if (call == nullptr || call->carrier == nullptr || call->userData == nullptr) {
            return;
        }
        auto* node    = static_cast<ScheduledNode*>(call->userData);
        auto* carrier = static_cast<ECS::Carrier<ServicesT>*>(call->carrier);

        FillSlices(*node, call->querySets);

        ICommandBuffer* cmdPtr = nullptr;
        if (node->usesCommandBuffer && node->cmdAdapter && call->ecb != nullptr) {
            node->cmdAdapter->Bind(call->ecb);
            cmdPtr = node->cmdAdapter.Get();
        }

        const System::RunContext runCtx {
            .dt         = carrier->frame.dt.value,
            .alpha      = carrier->frame.alpha.value,
            .frameIndex = carrier->frame.frame.value,
            .commands   = cmdPtr,
            .events     = node->events,
            .slices     = node->slices.empty() ? Span<const ComponentSlice> {} : Span<const ComponentSlice>(node->slices.data(), node->slices.size()),
            .actions    = node->actions,
            .audio      = node->audio,
            .logger     = node->logger,
            .services   = node->services,
            .simulation = node->simulation,
        };

        // The frame state crosses into the plugin's code as a reflected chain,
        // built on this frame and valid only for this call. The node carries the
        // RunContext type ID, its LayoutHash and its size, and the system's own
        // DispatchContext confirms all three before reading a field -- so a
        // system compiled against a different RunContext is skipped rather than
        // handed a struct it would misread.
        const auto contextChain = COM::InChain(runCtx);
        node->run(contextChain, node->userdata);

        if (node->cmdAdapter) {
            node->cmdAdapter->Unbind();
        }
    }
};

SystemSchedulerAdapter::SystemSchedulerAdapter(
    ZHLN::World* world, RenderGraphPtr renderGraph, Ref<EventBusAdapter> events
) noexcept
    : _world(world)
    , _renderGraph(renderGraph)
    , _events(std::move(events)) {}

SystemSchedulerAdapter::~SystemSchedulerAdapter() noexcept {
    Detach();
}

void SystemSchedulerAdapter::SetRunContextServices(
    const IActionReader* actions, IAudioPost* audio, ILogger* logger, IServiceRegistry* services,
    ISimulation* simulation
) noexcept {
    _mutex.lock();
    _actions    = actions;
    _audio      = audio;
    _logger     = logger;
    _services   = services;
    _simulation = simulation;
    for (auto& node: _nodes) {
        node->actions    = actions;
        node->audio      = audio;
        node->logger     = logger;
        node->services   = services;
        node->simulation = simulation;
    }
    _mutex.unlock();
}

// The interfaces a System::Spec may require, and the RunContext field each one
// is. Deliberately a closed set: these are exactly the pointers a scheduled
// system can be handed. Anything else is refused at registration rather than
// promised and then found null mid-frame, because the scheduler has no way to
// provide an interface that does not appear in RunContext.
bool SystemSchedulerAdapter::ProvidesRunContextCapability(const InterfaceID id, const bool usesCommandBuffer) const noexcept {
    if (id == InterfaceIdOf<IActionReader>()) return _actions != nullptr;
    if (id == InterfaceIdOf<IAudioPost>()) return _audio != nullptr;
    if (id == InterfaceIdOf<ILogger>()) return _logger != nullptr;
    if (id == InterfaceIdOf<IServiceRegistry>()) return _services != nullptr;
    if (id == InterfaceIdOf<ISimulation>()) return _simulation != nullptr;
    if (id == InterfaceIdOf<IEventBus>()) return _events.Get() != nullptr;
    // Not host-owned: the scheduler binds one to this node's callback only when
    // the spec asked for it, so requiring ICommandBuffer without setting
    // usesCommandBuffer is a contradiction the spec has to resolve.
    if (id == InterfaceIdOf<ICommandBuffer>()) return usesCommandBuffer;
    return false;
}

void SystemSchedulerAdapter::Detach() noexcept {
    std::vector<std::unique_ptr<ScheduledNode>> released;
    _mutex.lock();
    if (_world != nullptr) {
        _world->GetPrePhysicsGraph().ClearDynamicSystems();
        _world->GetFixedStepGraph().ClearDynamicSystems();
        _world->GetUpdateGraph().ClearDynamicSystems();
        _world = nullptr;
    }
    if (_renderGraph != nullptr) {
        _renderGraph->ClearDynamicSystems();
        _renderGraph = nullptr;
    }
    released = std::move(_nodes);
    _events  = {};
    _mutex.unlock();
}

Result<uint64_t, System::Error> SystemSchedulerAdapter::RegisterSystem(const ChainInNode* descChain) noexcept {
    if (descChain == nullptr) {
        return System::Error::NullArgument;
    }

    System::Spec         desc {};
    bool               hasDesc = false;
    const Result<void> chainRes =
        DispatchInChain<System::Spec>(descChain, [&](const System::Spec& in) -> Result<void> {
            desc    = in;
            hasDesc = true;
            return Success;
        });
    if (!chainRes.HasValue()) {
        return chainRes.Error() == Error::LayoutMismatch ? System::Error::ComponentLayoutMismatch
             : chainRes.Error() == Error::NullArgument   ? System::Error::NullArgument
                                                         : System::Error::InvalidArgument;
    }
    if (!hasDesc) {
        return System::Error::InvalidArgument;
    }
    if (desc.run == nullptr) {
        return System::Error::NullArgument;
    }
    if (desc.usesSimulation && desc.stage != System::Stage::PrePhysics && desc.stage != System::Stage::FixedStep) {
        // The physics capability is only meaningful (and only serialized)
        // in the physics-adjacent stages.
        return System::Error::InvalidArgument;
    }
    const std::string_view name = ToView(desc.name);
    if (name.empty()) {
        return System::Error::InvalidArgument;
    }
    if (desc.stage != System::Stage::PrePhysics && desc.stage != System::Stage::FixedStep &&
        desc.stage != System::Stage::Update && desc.stage != System::Stage::Render) {
        return System::Error::UnsupportedStage;
    }
    if (desc.accesses.size() > 0 && desc.accesses.data() == nullptr) {
        return System::Error::NullArgument;
    }
    if (desc.eventAccesses.size() > 0 && desc.eventAccesses.data() == nullptr) {
        return System::Error::NullArgument;
    }
    if (desc.requiredInterfaces.size() > 0 && desc.requiredInterfaces.data() == nullptr) {
        return System::Error::NullArgument;
    }

    ECS::DynamicPlacement placement = ECS::DynamicPlacement::Append;
    switch (desc.placement) {
        case System::Placement::Append: placement = ECS::DynamicPlacement::Append; break;
        case System::Placement::Before: placement = ECS::DynamicPlacement::Before; break;
        case System::Placement::After:  placement = ECS::DynamicPlacement::After;  break;
        default:                           return System::Error::InvalidArgument;
    }

    const std::string_view anchor = ToView(desc.anchor);
    if (placement != ECS::DynamicPlacement::Append && anchor.empty()) {
        return System::Error::AnchorNotFound;
    }

    // Validate no conflicting overlapping accesses to the same component key
    // inside this single system descriptor (e.g. Read<T> + Write<T> or Write<T> + Write<T>).
    std::vector<uint64_t> compKeys;
    compKeys.reserve(desc.accesses.size());
    for (size_t i = 0; i < desc.accesses.size(); ++i) {
        const System::ComponentAccess& acc  = desc.accesses.data()[i];
        const std::string_view     tstr = ToView(acc.TypeName());
        if (tstr.empty() || acc.Size() == 0 || acc.Alignment() == 0 || (acc.Alignment() & (acc.Alignment() - 1)) != 0 || acc.LayoutHash() == 0) {
            return System::Error::InvalidArgument;
        }
        const uint64_t key = Hash64(tstr);
        for (size_t prev = 0; prev < i; ++prev) {
            if (compKeys[prev] == key && (acc.Writable() || desc.accesses.data()[prev].Writable())) {
                return System::Error::ConflictingAccess;
            }
        }
        compKeys.push_back(key);
    }

    // Validate/register event channels before touching the graph.
    if (_events) {
        for (size_t i = 0; i < desc.eventAccesses.size(); ++i) {
            const System::EventAccess& ev = desc.eventAccesses.data()[i];
            const auto             rv = _events->ValidateOrRegisterChannel(ev.TypeName(), ev.Size(), ev.Alignment(), ev.LayoutHash());
            if (!rv.HasValue()) {
                return rv.Error() == Error::LayoutMismatch ? System::Error::ComponentLayoutMismatch
                     : rv.Error() == Error::AllocationFailed ? System::Error::AllocationFailed
                                                             : System::Error::InvalidArgument;
            }
        }
    }

    _mutex.lock();
    if (_world == nullptr) {
        _mutex.unlock();
        return System::Error::InvalidArgument;
    }

    ECS::SystemGraphCore* graphPtr = GraphFor(*_world, _renderGraph, desc.stage);
    if (graphPtr == nullptr) {
        _mutex.unlock();
        return System::Error::UnsupportedStage;
    }
    ECS::SystemGraphCore& graph = *graphPtr;
    if (graph.IsExecuting()) {
        _mutex.unlock();
        return System::Error::SchedulerBusy;
    }
    if (graph.HasSystem(name)) {
        _mutex.unlock();
        return System::Error::DuplicateName;
    }
    if (placement != ECS::DynamicPlacement::Append && !graph.HasSystem(anchor)) {
        _mutex.unlock();
        return System::Error::AnchorNotFound;
    }

    // Every capability this system says it cannot run without must be one this
    // host actually publishes in RunContext. Checked here, once, so the system
    // itself never has to test a borrowed pointer for null on every frame.
    for (size_t i = 0; i < desc.requiredInterfaces.size(); ++i) {
        if (!ProvidesRunContextCapability(desc.requiredInterfaces.data()[i], desc.usesCommandBuffer)) {
            _mutex.unlock();
            return System::Error::MissingRequiredInterface;
        }
    }

    auto* rawNode = new (std::nothrow) ScheduledNode();
    if (rawNode == nullptr) {
        _mutex.unlock();
        return System::Error::AllocationFailed;
    }
    std::unique_ptr<ScheduledNode> node(rawNode);
    if (desc.usesCommandBuffer) {
        auto* rawCmd = new (std::nothrow) NodeCommandBufferAdapter();
        if (rawCmd == nullptr) {
            _mutex.unlock();
            return System::Error::AllocationFailed;
        }
        node->cmdAdapter = Ref<NodeCommandBufferAdapter>::Adopt(rawCmd);
    }

    ECS::Registry&                   registry = _world->GetRegistry();
    std::vector<ECS::ResourceAccess> resourceAccesses;
    resourceAccesses.reserve(desc.accesses.size() + desc.eventAccesses.size());
    node->accesses.reserve(desc.accesses.size());
    node->slices.resize(desc.accesses.size());

    for (size_t i = 0; i < desc.accesses.size(); ++i) {
        const System::ComponentAccess& acc = desc.accesses.data()[i];
        ECS::SparseSet*            set = nullptr;
        const ECS::RawSlotStatus   st =
            registry.EnsureRawSlot(ToView(acc.TypeName()), acc.Size(), acc.Alignment(), acc.LayoutHash(), acc.Writable(), set);
        if (st != ECS::RawSlotStatus::Ok) {
            _mutex.unlock();
            return MapSlotStatus(st);
        }
        (void)set;
        node->accesses.push_back(BoundAccess {
            .stride   = acc.Size(),
            .writable = acc.Writable(),
        });
        resourceAccesses.push_back(ECS::ResourceAccess {
            .domain = ECS::AccessDomain::Component,
            .mode   = acc.Writable() ? ECS::Access::Write : ECS::Access::Read,
            .key    = compKeys[i],
        });
    }

    for (size_t i = 0; i < desc.eventAccesses.size(); ++i) {
        const System::EventAccess& ev  = desc.eventAccesses.data()[i];
        const uint64_t         key = Hash64(ToView(ev.TypeName()));
        resourceAccesses.push_back(ECS::ResourceAccess {
            .domain = ECS::AccessDomain::Event,
            .mode   = ev.Writable() ? ECS::Access::Write : ECS::Access::Read,
            .key    = key,
        });
    }

    const uint64_t token     = _nextToken++;
    node->token              = token;
    node->ownerTag           = desc.ownerTag;
    node->stage              = desc.stage;
    node->run                = desc.run;
    node->userdata           = desc.userdata;
    node->reset              = desc.reset;
    node->usesCommandBuffer  = desc.usesCommandBuffer;
    node->usesSimulation     = desc.usesSimulation;
    node->events             = _events.Get();
    node->actions            = _actions;
    node->audio              = _audio;
    node->logger             = _logger;
    node->services           = _services;
    node->simulation         = _simulation;

    if (desc.usesSimulation) {
        // One shared Service key: every Simulation user conflicts with every
        // other, so the graph serializes them instead of running physics
        // calls concurrently on worker fibers.
        resourceAccesses.push_back(ECS::ResourceAccess {
            .domain = ECS::AccessDomain::Service,
            .mode   = ECS::Access::Write,
            .key    = Hash64(StringView("ZHLN::ISimulation")),
        });
    }

    ECS::DynamicSystemSpec spec;
    spec.token             = token;
    spec.name.assign(name.data(), name.size());
    spec.placement         = placement;
    spec.anchor.assign(anchor.data(), anchor.size());
    spec.updateFunc        = (desc.stage == System::Stage::Render) ? &ScheduledNode::Invoke<RenderServices>
                                                                  : &ScheduledNode::Invoke<SimServices>;
    spec.userData          = node.get();
    spec.reset             = node->reset != nullptr ? &ScheduledNode::Reset : nullptr;
    spec.accesses          = std::move(resourceAccesses);
    spec.queryKeys         = std::move(compKeys);
    spec.usesCommandBuffer = desc.usesCommandBuffer;
    spec.enabled           = desc.enabled;

    const ECS::DynamicAddStatus addStatus = graph.AddDynamicSystem(std::move(spec));
    if (addStatus != ECS::DynamicAddStatus::Ok) {
        _mutex.unlock();
        return MapDynamicStatus(addStatus);
    }

    // Transfer userdata cleanup ownership only after the graph accepts the node.
    node->destroy = desc.destroy;
    _nodes.push_back(std::move(node));
    _mutex.unlock();
    return token;
}

void SystemSchedulerAdapter::UnregisterSystem(uint64_t token) noexcept {
    if (token == 0) {
        return;
    }
    std::unique_ptr<ScheduledNode> removed;
    _mutex.lock();
    if (_world == nullptr) {
        _mutex.unlock();
        return;
    }
    for (auto it = _nodes.begin(); it != _nodes.end(); ++it) {
        if ((*it)->token == token) {
            ECS::SystemGraphCore* graph = GraphFor(*_world, _renderGraph, (*it)->stage);
            if (graph == nullptr || !graph->RemoveDynamicSystem(token)) {
                _mutex.unlock();
                return;
            }
            removed = std::move(*it);
            _nodes.erase(it);
            _mutex.unlock();
            return;
        }
    }
    _mutex.unlock();
}

void SystemSchedulerAdapter::UnregisterSystemsByOwner(uint64_t ownerTag) noexcept {
    if (ownerTag == 0) {
        return;
    }
    std::vector<std::unique_ptr<ScheduledNode>> removed;
    _mutex.lock();
    if (_world == nullptr) {
        _mutex.unlock();
        return;
    }
    for (size_t i = _nodes.size(); i > 0; --i) {
        auto& node = _nodes[i - 1];
        if (node->ownerTag != ownerTag) {
            continue;
        }
        ECS::SystemGraphCore* graph = GraphFor(*_world, _renderGraph, node->stage);
        if (graph != nullptr) {
            (void)graph->RemoveDynamicSystem(node->token);
        }
        removed.push_back(std::move(node));
        _nodes.erase(_nodes.begin() + static_cast<std::ptrdiff_t>(i - 1));
    }
    _mutex.unlock();
    // `removed` destroys (and invokes destroy callbacks) outside `_mutex`.
}

bool SystemSchedulerAdapter::SetSystemEnabled(uint64_t token, bool enabled) noexcept {
    if (token == 0) {
        return false;
    }
    _mutex.lock();
    if (_world == nullptr) {
        _mutex.unlock();
        return false;
    }
    for (const auto& node: _nodes) {
        if (node->token == token) {
            ECS::SystemGraphCore* graph = GraphFor(*_world, _renderGraph, node->stage);
            const bool ok = graph != nullptr && graph->SetDynamicSystemEnabled(token, enabled);
            _mutex.unlock();
            return ok;
        }
    }
    _mutex.unlock();
    return false;
}

bool SystemSchedulerAdapter::HasSystem(System::Stage stage, StringView name) const noexcept {
    const std::string_view sv = ToView(name);
    if (sv.empty()) {
        return false;
    }
    _mutex.lock();
    if (_world == nullptr) {
        _mutex.unlock();
        return false;
    }
    const ECS::SystemGraphCore* graph = GraphFor(*_world, _renderGraph, stage);
    const bool found = graph != nullptr && graph->HasSystem(sv);
    _mutex.unlock();
    return found;
}

uint32_t SystemSchedulerAdapter::SystemCount(System::Stage stage) const noexcept {
    _mutex.lock();
    if (_world == nullptr) {
        _mutex.unlock();
        return 0;
    }
    const ECS::SystemGraphCore* graph = GraphFor(*_world, _renderGraph, stage);
    const uint32_t count = graph != nullptr ? static_cast<uint32_t>(graph->GetSystemCount()) : 0;
    _mutex.unlock();
    return count;
}

Ref<SystemSchedulerAdapter> CreateSystemSchedulerAdapter(
    ZHLN::World* world, SystemSchedulerAdapter::RenderGraphPtr renderGraph, Ref<EventBusAdapter> events
) noexcept {
    auto* raw = new (std::nothrow) SystemSchedulerAdapter(world, renderGraph, std::move(events));
    return raw != nullptr ? Ref<SystemSchedulerAdapter>::Adopt(raw) : Ref<SystemSchedulerAdapter> {};
}

} // namespace ZHLN::COM
