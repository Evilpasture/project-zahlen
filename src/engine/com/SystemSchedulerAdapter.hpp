// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "EventBusAdapter.hpp"

#include <Zahlen/COM/ISystemScheduler.hpp>
#include <Zahlen/Core/COM/Ref.hpp>
#include <threading/Mutex.hpp>

#include <cstdint>
#include <memory>
#include <vector>

namespace ZHLN {
class Engine;
}

namespace ZHLN::COM {

// Engine-owned implementation of ISystemScheduler. Bridges COM::System::Spec
// nodes into ZHLN::Engine's UpdateGraph (SimGraph) and RenderGraph with full
// component/event Read/Write hazard edges and per-node borrowed ICommandBuffer.
class SystemSchedulerAdapter final : public Implements<SystemSchedulerAdapter, ISystemScheduler> {
  public:
    SystemSchedulerAdapter(ZHLN::Engine* engine, Ref<EventBusAdapter> events) noexcept;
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

    // Removes all dynamic plugin nodes from both engine graphs and disconnects
    // from ZHLN::Engine. Called during COM::Engine::~Engine() while the engine
    // is still alive so any surviving external Ref<ISystemScheduler> degrades
    // safely to a no-op instead of dangling.
    void DetachEngine() noexcept;
    void SetRunContextServices(const IActionReader* actions, IAudioPost* audio, ILogger* logger, IServiceRegistry* services, ISimulation* simulation) noexcept;

  private:
    struct ScheduledNode;

    mutable Mutex                               _mutex {};
    ZHLN::Engine*                               _engine = nullptr;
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
    ZHLN::Engine* engine, Ref<EventBusAdapter> events
) noexcept;

} // namespace ZHLN::COM
