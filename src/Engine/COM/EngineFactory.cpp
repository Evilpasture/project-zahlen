// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Engine.hpp"
#include "LogBridge.hpp"
#include "RawSinkLogger.hpp"
#include "ServiceRegistry.hpp"

#include <Zahlen/COM/EngineFactory.hpp>
#include <Zahlen/Config.hpp>
#include <Engine/World.hpp>
#include <Render/GraphDump.hpp>

#include <cstdint>
#include <memory>
#include <new>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>

namespace ZHLN::COM {

static_assert(AuditInterfaceABI<ILogger>(), "ILogger violates the COM ABI rules.");
static_assert(AuditInterfaceABI<ILoggerHub>(), "ILoggerHub violates the COM ABI rules.");

static_assert(AuditInterfaceABI<IEngine>());
static_assert(AuditInterfaceABI<IWindowHost>());
static_assert(AuditInterfaceABI<IFramePipeline>());
static_assert(AuditInterfaceABI<IGraphicsDevice>());
static_assert(AuditInterfaceABI<IEntities>());
static_assert(AuditInterfaceABI<IEntityLifecycle>());
static_assert(AuditInterfaceABI<ISimulation>());
static_assert(AuditInterfaceABI<IAudioDevice>());
static_assert(AuditInterfaceABI<IAudioPost>());
static_assert(AuditInterfaceABI<IActionReader>());
static_assert(AuditInterfaceABI<IActionContext>());
static_assert(AuditInterfaceABI<IState>());
static_assert(AuditInterfaceABI<IDebugDraw>());
static_assert(AuditInterfaceABI<IServiceRegistry>());

// --- Factory ----------------------------------------------------------------

auto CreateEngine(const ChainInNode* configChain, ILogger* logger) noexcept -> Result<IEngine*> {
    EngineConfig config {};

    const Result<void> chainRes =
        DispatchInChain<AppConfig, WindowConfig, RenderConfig, PhysicsConfig, DeviceLostConfig>(
            configChain, [&]<typename NodeT>(const NodeT& node) -> Result<void> {
                if constexpr (std::is_same_v<NodeT, AppConfig>) {
                    const std::string_view nameView(node.appName);
                    if (!nameView.empty()) config.appName = node.appName;
                    config.logLevel = node.logLevel;
                } else if constexpr (std::is_same_v<NodeT, WindowConfig>) {
                    config.width      = node.width;
                    config.height     = node.height;
                    config.fullscreen = node.fullscreen;
                    config.vsync      = node.vsync;
                    config.headless   = node.headless;
                } else if constexpr (std::is_same_v<NodeT, RenderConfig>) {
                    config.validationMode            = node.validationMode;
                    config.enableMeshShading         = node.enableMeshShading;
                    config.enablePipelineBinaries    = node.enablePipelineBinaries;
                    config.initialPipelineBinaryData = std::span<const uint8_t>(node.initialPipelineBinary);
                    config.crashDumpSink             = node.crashDumpSink;
                    config.crashDumpSinkUser         = node.crashDumpSinkUser;
                } else if constexpr (std::is_same_v<NodeT, PhysicsConfig>) {
                    config.physics = node;
                } else if constexpr (std::is_same_v<NodeT, DeviceLostConfig>) {
                    if (node.policy != DeviceLostPolicy::Recover && node.policy != DeviceLostPolicy::Terminate) {
                        return Error::InvalidArgument;
                    }
                    config.deviceLostPolicy = node.policy;
                }
                return Success;
            });
    if (!chainRes.HasValue()) return ToComError(chainRes.Error());

    // The logger exists before the engine so startup failures log into the
    // caller's sink, honoring AppConfig::logLevel.
    Ref<ILoggerHub> ownedLogger;
    if (logger == nullptr) {
        // A sink published before this factory ran is a *host* sink: a test
        // framework's capture ring, a harness counter, an app's own writer. It
        // must keep seeing every line -- DeviceLostCount and friends read from
        // it -- but the minted hub must not join it with a console sink behind
        // the host's back: that second stderr sink answers to config.logLevel,
        // not to `ztest -q`'s SetLogLevel(Off), so quiet test runs grew a
        // duplicate copy of every engine line on stderr.
        //
        // So when a host sink is present, the hub disables the default console
        // sink via ConsoleSinkConfig{.enabled = false} and attaches only the
        // host sink adapter via AddSink.
        Ref<ILogger> hostAdapter;
        if (const ZHLN::LogSink previous = ZHLN::GetLogSink(); previous.write != nullptr) {
            auto* adapter = new (std::nothrow) RawSinkLogger(previous);
            if (adapter == nullptr) return Error::AllocationFailed;
            hostAdapter = Ref<ILogger>::Adopt(adapter);
        }
        auto made = hostAdapter
            ? ZHLN::CreateLogger(config.logLevel, ConsoleSinkConfig {.enabled = false})
            : ZHLN::CreateLogger(config.logLevel);
        if (!made) return ToComError(made.error());
        if (hostAdapter) {
            if (const auto added = (*made)->AddSink(hostAdapter.Get()); !added.HasValue()) {
                return ToComError(added.Error());
            }
        }
        ownedLogger = std::move(*made);
        logger      = ownedLogger.Get();
    }
    // The engine is engine-first: it receives the host logger as a plain
    // Layer-0 sink (gate + writer in one value) and never names ILogger. The
    // Refs above keep the COM objects alive for the engine's whole life.
    //
    // That sink becomes the process ambient sink in BOTH cases, so every ambient
    // ZHLN::Log inside Vulkan, Render, Audio and the frame loop lands in the same
    // pipeline as the engine's explicit lines: one format, one level. A minted
    // hub already chained whatever the host had installed (above), so nothing is
    // added behind a caller's back.

    // The caller's logger arrived across the DSO boundary, so its static type
    // is a claim. Confirm it through its own QueryInterface and take a separate
    // reference, which leaves the caller's reference untouched; everything below
    // uses the verified pointer, so nothing is called through a logger that is
    // not one.
    Ref<ILogger> hostLogger = VerifyAndRetain(logger);
    if (hostLogger.Get() == nullptr) return Error::LayoutMismatch;
    logger = hostLogger.Get();

    const ZHLN::LogSink ambientSink = ZHLN::LogBridge::ToSink(logger);
    auto created = ZHLN::Engine::Create(config, ambientSink);
    if (!created) return ToComError(created.error());

    (*created)->EmplaceService<EngineConfig>((*created)->Configuration());

    Ref<IServiceRegistry> services = CreateServiceRegistry();
    if (!services) return Error::AllocationFailed;

    Ref<EventBusAdapter> events = CreateEventBusAdapter(&(*created)->GetEventBus());
    if (!events) return Error::AllocationFailed;

    Ref<SystemSchedulerAdapter> scheduler = CreateSystemSchedulerAdapter(&(*created)->GetWorld(), &(*created)->GetRenderGraph(), events);
    if (!scheduler) return Error::AllocationFailed;
    IServiceRegistry* servicesView = services.Get();
    Ref<SystemSchedulerAdapter> schedulerContext = scheduler;

    auto* instance = new (std::nothrow) Engine(
        std::move(*created),
        std::move(hostLogger),
        std::move(services),
        std::move(events),
        std::move(scheduler)
    );
    if (instance == nullptr) return Error::AllocationFailed;
    // The scheduler's audio capability is exactly what the engine lends: null
    // when the device did not initialize, so a system that takes AudioPost is
    // refused at registration there rather than handed a device that is not.
    schedulerContext->SetRunContextServices(
        static_cast<IActionReader*>(static_cast<IActionContext*>(instance)),
        static_cast<IAudioPost*>(instance->Borrow(InterfaceIdOf<IAudioPost>())),
        logger,
        servicesView,
        static_cast<ISimulation*>(instance)
    );
    return static_cast<IEngine*>(instance);
}


auto RenderGraphDump(AAMode mode) noexcept -> IArrayView<char>* {
    return MakeCharArrayView(ZHLN::Renderer::GetRenderGraphDump(mode));
}

} // namespace ZHLN::COM
