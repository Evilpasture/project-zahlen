// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "EventBusAdapter.hpp"

#include <Zahlen/COM/ISystemScheduler.hpp>
#include <Zahlen/Core/COM/Ref.hpp>
#include <Threading/Mutex.hpp>

#include <cstdint>
#include <memory>
#include <vector>

namespace ZHLN {
class World;
struct RenderServices;
namespace ECS {
template <typename Services>
class SystemGraph;
}
}

namespace ZHLN::COM {

// Implementation of ISystemScheduler shared by COM::Engine and COM::LogicWorld.
// Bridges COM::System::Spec nodes into a World's simulation graphs (PrePhysics,
// FixedStep, Update) and an optional RenderGraph with full component/event
// Read/Write hazard edges and per-node borrowed ICommandBuffer.
class SystemSchedulerAdapter final : public Implements<SystemSchedulerAdapter, ISystemScheduler> {
  public:
    using RenderGraphPtr = ECS::SystemGraph<RenderServices>*;

    SystemSchedulerAdapter(ZHLN::World* world, RenderGraphPtr renderGraph, Ref<EventBusAdapter> events) noexcept;
    ~SystemSchedulerAdapter() noexcept;

    SystemSchedulerAdapter(const SystemSchedulerAdapter&)            = delete;
    SystemSchedulerAdapter& operator=(const SystemSchedulerAdapter&) = delete;

    [[nodiscard]] Result<uint64_t, System::Error> RegisterSystem(
        const ChainInNode* descChain
    ) noexcept override;

    void UnregisterSystem(uint64_t token) noexcept override;
    void UnregisterSystemsByOwner(uint64_t ownerTag) noexcept override;
    bool SetSystemEnabled(uint64_t token, bool enabled) noexcept override;
    [[nodiscard]] bool HasSystem(System::Stage stage, StringView name) const noexcept override;
    [[nodiscard]] uint32_t SystemCount(System::Stage stage) const noexcept override;

    // Removes all dynamic plugin nodes from the attached graphs and disconnects
    // from the World and optional RenderGraph. Called during owner teardown
    // while the graphs are still alive so any surviving external
    // Ref<ISystemScheduler> degrades safely to a no-op instead of dangling.
    void Detach() noexcept;
    void SetRunContextServices(const IActionReader* actions, IAudioPost* audio, ILogger* logger, IServiceRegistry* services, ISimulation* simulation) noexcept;

  private:
    struct ScheduledNode;

    // Whether the per-frame RunContext this scheduler fills will carry a usable
    // pointer for `id`. `usesCommandBuffer` comes from the spec, because the
    // command buffer is created per node rather than owned by the host.
    [[nodiscard]] bool ProvidesRunContextCapability(InterfaceID id, bool usesCommandBuffer) const noexcept;

    mutable Mutex                               _mutex {};
    ZHLN::World*                                _world = nullptr;
    RenderGraphPtr                              _renderGraph = nullptr;
    Ref<EventBusAdapter>                        _events {};
    const IActionReader*                        _actions = nullptr;
    IAudioPost*                                 _audio = nullptr;
    ILogger*                                    _logger = nullptr;
    IServiceRegistry*                           _services = nullptr;
    ISimulation*                                _simulation = nullptr;
    std::vector<std::unique_ptr<ScheduledNode>> _nodes {};
    uint64_t                                    _nextToken = 1;
};

[[nodiscard]] Ref<SystemSchedulerAdapter> CreateSystemSchedulerAdapter(
    ZHLN::World* world, SystemSchedulerAdapter::RenderGraphPtr renderGraph, Ref<EventBusAdapter> events
) noexcept;

} // namespace ZHLN::COM
